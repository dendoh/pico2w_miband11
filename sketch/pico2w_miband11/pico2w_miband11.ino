// SPDX-License-Identifier: AGPL-3.0-or-later
// Forward UART0 UTF-8 text from the Raspberry Pi Pico 2 W to a Smart Band 11 NFC.
// Adapted from the Gadgetbridge Xiaomi protocol and dendoh/miband-notify.
// See NOTICE.md for authors and LICENSE for distribution terms.

#include <Arduino.h>
#include <BTstackLib.h>
#include <BluetoothLock.h>
#include <bearssl/bearssl.h>
#include <pico/rand.h>
#include <time.h>
#include "band11_config.h"
#include "UartInbox.h"

extern "C" {
#include "classic/rfcomm.h"
#include "classic/sdp_client.h"
#include "classic/sdp_client_rfcomm.h"
#include "btstack_event.h"
#include "gap.h"
}

static_assert(sizeof(band_addr) == 6, "Enter the six bytes of your band address");
static_assert(sizeof(BAND11_AUTH_KEY) == 16, "Enter the 16 bytes of your band key");
static const uint8_t V1_PREAMBLE[3] = {0xBA, 0xDC, 0xFE};
static const uint8_t V2_PREAMBLE[2] = {0xA5, 0xA5};
static const uint8_t SESSION_REQUEST[] = {
  0x01,0x01,0x03,0x00,0x01,0x00,0x00,0x02,0x02,0x00,0x00,
  0xFC,0x03,0x02,0x00,0x20,0x00,0x04,0x02,0x00,0x10,0x27
};

static constexpr uint32_t uart_baud = 9600;
static constexpr uint8_t uart_rx_pin = 1;
static constexpr uint32_t link_timeout_ms = 15000;
static constexpr uint32_t ack_timeout_ms = 10000;
static UartInbox inbox;
// Keep the head in RAM until the callback resolves it. Only loop() pops.
enum class Delivery { Idle, Queued, Written, Complete };
static Delivery delivery = Delivery::Idle;
static uint32_t queued_ms, connected_ms;
static bool closing = false, reconnect_needed = false;
static uint16_t rfcomm_cid = 0;
static bool stack_ready = false, sdp_pending = false, opening = false;
static bool v1_done = false, session_started = false;
static uint8_t spp_channel = 0;
static bool version_probe_pending = false;
static bool authenticated = false;
static bool proof_sent = false;
static uint32_t authenticated_ms, notification_id;
static time_t build_time;
static uint32_t last_attempt_ms = 0, last_heartbeat_ms = 0;
static uint8_t rxbuf[2048];
static size_t rxused = 0;
struct OutFrame { uint8_t bytes[920]; uint16_t len; };
static OutFrame outq[4];
static uint8_t out_head=0, out_tail=0, out_count=0;
static bool can_send_requested=false;
static uint8_t tx_sequence = 0, notify_sequence = 0;
static uint8_t rx_key[16], tx_key[16], rx_nonce[4], tx_nonce[4];
static uint8_t phone_nonce[16], watch_nonce[16];

static void packet_handler(uint8_t, uint16_t, uint8_t *, uint16_t);

static size_t put_varint(uint8_t *out, size_t pos, uint64_t value) {
  while (value >= 128) { out[pos++] = (uint8_t)(value | 0x80); value >>= 7; }
  out[pos++] = (uint8_t)value;
  return pos;
}
static size_t put_uint(uint8_t *out, size_t pos, uint32_t field, uint64_t value) {
  pos = put_varint(out, pos, ((uint64_t)field << 3));
  return put_varint(out, pos, value);
}
static size_t put_blob(uint8_t *out, size_t pos, uint32_t field, const uint8_t *data, size_t len) {
  pos = put_varint(out, pos, ((uint64_t)field << 3) | 2);
  pos = put_varint(out, pos, len);
  memcpy(out + pos, data, len);
  return pos + len;
}
static size_t put_text(uint8_t *out, size_t pos, uint32_t field, const char *s) {
  return put_blob(out, pos, field, (const uint8_t *)s, strlen(s));
}

static bool read_varint(const uint8_t *data, size_t len, size_t *pos, uint64_t *value) {
  *value = 0;
  for (unsigned shift = 0; shift < 70; shift += 7) {
    if (*pos >= len) return false;
    uint8_t b = data[(*pos)++];
    if (shift == 63 && b > 1) return false;
    *value |= (uint64_t)(b & 0x7F) << shift;
    if (!(b & 0x80)) return true;
  }
  return false;
}
static bool field_bytes(const uint8_t *data, size_t len, uint32_t wanted,
                        const uint8_t **value, size_t *value_len) {
  size_t p = 0;
  while (p < len) {
    uint64_t tag, n;
    if (!read_varint(data, len, &p, &tag) || !(tag >> 3)) return false;
    uint8_t wire = tag & 7;
    if (wire == 0) {
      size_t start = p;
      if (!read_varint(data, len, &p, &n)) return false;
      if ((tag >> 3) == wanted) { *value = data + start; *value_len = p - start; return true; }
    } else if (wire == 2) {
      if (!read_varint(data, len, &p, &n) || n > len - p) return false;
      if ((tag >> 3) == wanted) { *value = data + p; *value_len = (size_t)n; return true; }
      p += (size_t)n;
    } else if (wire == 1 || wire == 5) {
      size_t nbytes = wire == 1 ? 8 : 4;
      if (nbytes > len - p) return false;
      if ((tag >> 3) == wanted) { *value = data + p; *value_len = nbytes; return true; }
      p += nbytes;
    } else return false;
  }
  return false;
}
static uint64_t field_uint(const uint8_t *data, size_t len, uint32_t wanted, uint64_t fallback=0) {
  const uint8_t *p; size_t n, pos=0; uint64_t value;
  if (!field_bytes(data, len, wanted, &p, &n) || !read_varint(p, n, &pos, &value)) return fallback;
  return value;
}

static void hmac256(const uint8_t *key, size_t key_len, const uint8_t *data,
                    size_t len, uint8_t out[32]) {
  br_hmac_key_context kc; br_hmac_context hc;
  br_hmac_key_init(&kc, &br_sha256_vtable, key, key_len);
  br_hmac_init(&hc, &kc, 0);
  br_hmac_update(&hc, data, len);
  br_hmac_out(&hc, out);
}
static void aes_ctr(const uint8_t key[16], uint8_t *data, size_t len) {
  br_aes_big_ctrcbc_keys aes;
  br_aes_big_ctrcbc_init(&aes, key, 16);
  uint8_t counter[16]; memcpy(counter, key, 16);
  size_t full = len & ~(size_t)15;
  if (full) br_aes_big_ctrcbc_ctr(&aes, counter, data, full);
  if (len > full) {
    uint8_t tail[16] = {};
    memcpy(tail, data + full, len - full);
    br_aes_big_ctrcbc_ctr(&aes, counter, tail, sizeof(tail));
    memcpy(data + full, tail, len - full);
  }
}
static bool aes_ccm_encrypt(const uint8_t key[16], const uint8_t nonce4[4],
                            const uint8_t *plain, size_t len, uint8_t *out) {
  br_aes_big_ctrcbc_keys aes;
  br_aes_big_ctrcbc_init(&aes, key, 16);
  br_ccm_context ccm;
  br_ccm_init(&ccm, (const br_block_ctrcbc_class **)&aes.vtable);
  uint8_t nonce[12], tag[4]; memcpy(nonce, nonce4, 4); memset(nonce + 4, 0, 8);
  if (!br_ccm_reset(&ccm, nonce, sizeof(nonce), 0, len, sizeof(tag))) return false;
  br_ccm_flip(&ccm);
  memcpy(out, plain, len);
  br_ccm_run(&ccm, 1, out, len);
  br_ccm_get_tag(&ccm, tag);
  memcpy(out + len, tag, sizeof(tag));
  return true;
}

static uint16_t crc16_arc(const uint8_t *data, size_t len) {
  uint16_t crc = 0;
  for (size_t i=0;i<len;i++) { crc ^= data[i]; for (int b=0;b<8;b++) crc = (crc >> 1) ^ ((crc & 1) ? 0xA001 : 0); }
  return crc;
}
static void pump_outbound() {
  if (rfcomm_cid && !closing && (out_count || version_probe_pending) && !can_send_requested) {
    can_send_requested=true;
    // This request may synchronously invoke the send-ready callback.
    if (rfcomm_request_can_send_now_event(rfcomm_cid)) {
      can_send_requested=false;
      reconnect_needed=true;
    }
  }
}
static bool send_v2(uint8_t type, uint8_t seq, const uint8_t *payload, size_t len) {
  if (!rfcomm_cid || len > 900 || out_count==4) { Serial.println("Cannot queue SPP frame"); return false; }
  OutFrame &f=outq[out_tail];
  f.bytes[0]=0xA5; f.bytes[1]=0xA5; f.bytes[2]=type&15; f.bytes[3]=seq;
  f.bytes[4]=len&255; f.bytes[5]=(len>>8)&255;
  uint16_t crc=crc16_arc(payload,len); f.bytes[6]=crc&255; f.bytes[7]=crc>>8;
  if (len) memcpy(f.bytes+8,payload,len);
  f.len=(uint16_t)(8+len); out_tail=(out_tail+1)&3; out_count++;
  pump_outbound();
  return true;
}
static size_t make_command(uint8_t *out, uint32_t kind, uint32_t subtype,
                           uint32_t payload_field, const uint8_t *payload, size_t payload_len) {
  size_t n=0; n=put_uint(out,n,1,kind); n=put_uint(out,n,2,subtype);
  if (payload_field) n=put_blob(out,n,payload_field,payload,payload_len);
  return n;
}
static bool send_command(uint32_t kind, uint32_t subtype, uint32_t payload_field,
                         const uint8_t *payload, size_t payload_len, bool auth_step=false) {
  uint8_t body[512];
  if (payload_len > sizeof(body)-20) return false;
  size_t n=make_command(body+2,kind,subtype,payload_field,payload,payload_len);
  body[0]=1;
  if (authenticated && !auth_step) { body[1]=2; aes_ctr(tx_key,body+2,n); }
  else body[1]=1;
  if (!send_v2(3,tx_sequence,body,n+2)) return false;
  ++tx_sequence;
  return true;
}

static void send_auth_request() {
  for (int i=0;i<16;i+=4) { uint32_t r=get_rand_32(); memcpy(phone_nonce+i,&r,4); }
  uint8_t nonce_blob[20], inner[32];
  size_t n=put_blob(nonce_blob,0,1,phone_nonce,16);
  size_t m=put_blob(inner,0,30,nonce_blob,n);
  send_command(1,26,3,inner,m,true);
  Serial.println("Sent Xiaomi auth step 1");
}
static void derive_session_keys() {
  uint8_t salt[32], prk[32], info1[]="miwear-auth\x01", t1[32], expand[45], t2[32], material[64];
  memcpy(salt,phone_nonce,16); memcpy(salt+16,watch_nonce,16);
  hmac256(salt,sizeof(salt),BAND11_AUTH_KEY,16,prk);
  hmac256(prk,sizeof(prk),info1,sizeof(info1)-1,t1);
  memcpy(expand,t1,32); memcpy(expand+32,"miwear-auth",11); expand[43]=2;
  hmac256(prk,sizeof(prk),expand,44,t2);
  memcpy(material,t1,32); memcpy(material+32,t2,32);
  memcpy(rx_key,material,16); memcpy(tx_key,material+16,16);
  memcpy(rx_nonce,material+32,4); memcpy(tx_nonce,material+36,4);
}
static void send_auth_step3() {
  uint8_t info[96], enc[112], step[160], digest_input[32], check[32];
  size_t n=0; n=put_uint(info,n,1,0);
  n=put_varint(info,n,(2<<3)|5); float temperature=34.0f; memcpy(info+n,&temperature,4); n+=4;
  n=put_text(info,n,3,"Pico 2W"); n=put_uint(info,n,4,224); n=put_text(info,n,5,"TW");
  if (!aes_ccm_encrypt(tx_key,tx_nonce,info,n,enc)) { Serial.println("AES-CCM encryption failed"); return; }
  memcpy(digest_input,phone_nonce,16); memcpy(digest_input+16,watch_nonce,16);
  hmac256(tx_key,16,digest_input,sizeof(digest_input),check);
  size_t q=0; q=put_blob(step,q,1,check,32); q=put_blob(step,q,2,enc,n+4);
  uint8_t outer[200]; size_t o=put_blob(outer,0,32,step,q);
  proof_sent=send_command(1,27,3,outer,o,true);
  if (proof_sent) Serial.println("Queued Xiaomi auth step 3");
}
static void on_command(const uint8_t *msg, size_t len) {
  uint64_t kind=field_uint(msg,len,1), subtype=field_uint(msg,len,2,UINT64_MAX);
  uint64_t status=field_uint(msg,len,100,UINT64_MAX);
  if (status!=UINT64_MAX && status!=0) {
    Serial.printf("Band returned error %lu for command %lu/%lu\n",
                  (unsigned long)status,(unsigned long)kind,(unsigned long)subtype);
    return;
  }
  const uint8_t *payload; size_t payload_len;
  if (kind==1 && subtype==26 && !authenticated && field_bytes(msg,len,3,&payload,&payload_len)) {
    const uint8_t *watch; size_t watch_len;
    const uint8_t *nonce; size_t nonce_len;
    if (field_bytes(payload,payload_len,31,&watch,&watch_len) &&
        field_bytes(watch,watch_len,1,&nonce,&nonce_len) && nonce_len==16) {
      memcpy(watch_nonce,nonce,16); derive_session_keys();
      uint8_t input[32], expected[32]; memcpy(input,watch_nonce,16); memcpy(input+16,phone_nonce,16);
      hmac256(rx_key,16,input,sizeof(input),expected);
      const uint8_t *mac; size_t mac_len;
      if (!field_bytes(watch,watch_len,2,&mac,&mac_len) || mac_len!=32 || memcmp(mac,expected,32)) {
        Serial.println("Band auth key mismatch"); return;
      }
      Serial.println("Band auth key verified"); send_auth_step3();
    } else Serial.println("Malformed auth step 1 reply");
  } else if (kind==1 && subtype==27 && proof_sent && !authenticated) {
    authenticated=true;
    authenticated_ms=millis();
    Serial.println("Xiaomi authentication complete");
    // Read the wake preference. Do not change any settings on the band.
    send_command(7,6,0,nullptr,0);
  } else if (kind==7 && authenticated) {
    if (subtype==0) {
      Serial.println(status==0 ? "Notification command returned status 0" :
                                 "Notification command reply without status");
    }
    if (!field_bytes(msg,len,9,&payload,&payload_len)) return;
    if (subtype==6) {
      uint64_t wake=field_uint(payload,payload_len,7,UINT64_MAX);
      Serial.printf("Wake screen for notifications = %s\n",wake==1?"on":wake==0?"off":"unknown");
    } else if (subtype==16) {
      const uint8_t *icon, *package; size_t icon_len, package_len;
      if (field_bytes(payload,payload_len,16,&icon,&icon_len) &&
          field_bytes(icon,icon_len,1,&package,&package_len) &&
          package_len && package_len<=strlen("org.python.miband") &&
          !memcmp(package,"org.python.miband",package_len))
        Serial.println("Band requested icon for Pico notification source");
    } else if (subtype==1) {
      const uint8_t *dismiss, *id; size_t dismiss_len, id_len;
      if (field_bytes(payload,payload_len,4,&dismiss,&dismiss_len) &&
          field_bytes(dismiss,dismiss_len,1,&id,&id_len) &&
          notification_id && field_uint(id,id_len,1,UINT64_MAX)==notification_id)
        Serial.println("Band reported dismissal of the latest notification");
    }
  }
}

// Approximate local time starting at compilation.
static time_t sketch_time() {
  const char *months="JanFebMarAprMayJunJulAugSepOctNovDec";
  char month[]={__DATE__[0],__DATE__[1],__DATE__[2],0};
  struct tm t={};
  t.tm_mon=(strstr(months,month)-months)/3;
  t.tm_mday=atoi(__DATE__+4);
  t.tm_year=atoi(__DATE__+7)-1900;
  t.tm_hour=atoi(__TIME__); t.tm_min=atoi(__TIME__+3); t.tm_sec=atoi(__TIME__+6);
  return mktime(&t);
}

static void send_notification() {
  if (!authenticated || !inbox.size() || delivery != Delivery::Idle) return;
  const auto &message = inbox.front();
  // Encoded package (19), app (9), title (6), placeholder (2), timestamp
  // (17), ID (at most 6), and up to 3 bytes for the body tag and length.
  uint8_t inner[256], notification2[264], notification[272];
  static_assert(19+9+6+2+17+6+3+UartInbox::bodyBytes <= sizeof(inner));
  time_t now=build_time + time_us_64()/1000000;
  struct tm t;
  char timestamp[16];
  if (!gmtime_r(&now,&t) || !strftime(timestamp,sizeof(timestamp),"%Y%m%dT%H%M%S",&t)) return;
  uint32_t id=(get_rand_32() & 0x7fffffff) | 1;
  size_t n=0;
  n=put_text(inner,n,1,"org.python.miband"); n=put_text(inner,n,2,"Pico 2W");
  n=put_text(inner,n,3,"UART"); n=put_text(inner,n,4,"");
  n=put_blob(inner,n,5,message.text,message.length);
  n=put_text(inner,n,6,timestamp); n=put_uint(inner,n,7,id);
  // xiaomi.proto: Command.notification(9) -> Notification.notification2(3)
  // -> Notification2.notification3(1) -> package, app, title, body, etc.
  size_t nested=put_blob(notification2,0,1,inner,n);
  size_t size=put_blob(notification,0,3,notification2,nested);
  notify_sequence=tx_sequence;
  delivery=Delivery::Queued;
  queued_ms=millis();
  if (send_command(7,0,9,notification,size)) {
    notification_id=id;
    Serial.printf("Notification frame %u, %u UTF-8 bytes\n",notify_sequence,(unsigned)message.length);
  } else {
    delivery=Delivery::Idle;
  }
}

static void process_v2(uint8_t type, uint8_t seq, uint8_t *payload, size_t len) {
  if (type==0) {
    Serial.printf("SPP retransmission requested at frame %u, reconnecting\n",seq);
    reconnect_needed=true;
    return;
  }
  if (type==1) {
    if (delivery==Delivery::Written && seq==notify_sequence) {
      delivery=Delivery::Complete;
      Serial.printf("SPP frame %u acknowledged. Display unconfirmed.\n",seq);
    }
    return;
  }
  if (type==2) {
    if (!session_started && len && payload[0]==2) { session_started=true; Serial.println("SPP v2 session started"); send_auth_request(); }
    return;
  }
  if (type!=3) return;
  send_v2(1,seq,nullptr,0);
  if (len<2 || payload[0]!=1) return;
  if (payload[1]==2) {
    if (len<2 || !authenticated) return;
    aes_ctr(rx_key,payload+2,len-2);
  } else if (payload[1]!=1) return;
  on_command(payload+2,len-2);
}
static void parse_stream() {
  while (rxused>=8) {
    if (rxbuf[0]==0xBA && rxbuf[1]==0xDC && rxbuf[2]==0xFE) {
      if (rxused<8) return;
      size_t n=8+rxbuf[5]+((size_t)rxbuf[6]<<8);
      if (rxused<n) return;
      if (!v1_done && n>=11 && rxbuf[10]>=2) {
        v1_done=true; Serial.printf("Band SPP version %u\n",rxbuf[10]);
        send_v2(2,0,SESSION_REQUEST,sizeof(SESSION_REQUEST));
      }
      memmove(rxbuf,rxbuf+n,rxused-n); rxused-=n; continue;
    }
    if (rxbuf[0]!=0xA5 || rxbuf[1]!=0xA5) {
      memmove(rxbuf,rxbuf+1,--rxused); continue;
    }
    size_t n=8+rxbuf[4]+((size_t)rxbuf[5]<<8);
    if (rxused<n) return;
    uint8_t type=rxbuf[2]&15, seq=rxbuf[3];
    uint16_t want=rxbuf[6]|((uint16_t)rxbuf[7]<<8);
    if (crc16_arc(rxbuf+8,n-8)==want) process_v2(type,seq,rxbuf+8,n-8);
    else Serial.println("SPP frame CRC mismatch");
    memmove(rxbuf,rxbuf+n,rxused-n); rxused-=n;
  }
}

static void start_sdp_query() {
  if (!stack_ready || sdp_pending || opening || rfcomm_cid) return;
  spp_channel=0; sdp_pending=true; last_attempt_ms=millis();
  Serial.println("Querying Band 11 SPP service over Classic SDP");
  uint8_t status=sdp_client_query_rfcomm_channel_and_name_for_uuid(packet_handler,band_addr,0x1101);
  if (status!=ERROR_CODE_SUCCESS) { sdp_pending=false; Serial.printf("SDP start failed 0x%02x\n",status); }
}

static void packet_handler(uint8_t type, uint16_t channel, uint8_t *packet, uint16_t size) {
  (void)channel;
  if (type==HCI_EVENT_PACKET) {
    switch (hci_event_packet_get_type(packet)) {
      case BTSTACK_EVENT_STATE:
        stack_ready=btstack_event_state_get_state(packet)==HCI_STATE_WORKING;
        if (stack_ready) { Serial.println("BTstack ready"); start_sdp_query(); }
        break;
      case HCI_EVENT_USER_CONFIRMATION_REQUEST: {
        bd_addr_t addr; hci_event_user_confirmation_request_get_bd_addr(packet,addr);
        if (opening && bd_addr_cmp(addr,band_addr)==0) gap_ssp_confirmation_response(addr);
        else gap_ssp_confirmation_negative(addr);
        break;
      }
      case SDP_EVENT_QUERY_RFCOMM_SERVICE:
        spp_channel=sdp_event_query_rfcomm_service_get_rfcomm_channel(packet);
        break;
      case SDP_EVENT_QUERY_COMPLETE: {
        sdp_pending=false;
        uint8_t result=sdp_event_query_complete_get_status(packet);
        if (result || !spp_channel) {
          Serial.printf("SPP service unavailable (SDP 0x%02x)\n",result);
          break;
        }
        Serial.printf("SPP RFCOMM channel %u\n",spp_channel);
        opening=true;
        result=rfcomm_create_channel(packet_handler,band_addr,spp_channel,nullptr);
        if (result) { opening=false; Serial.printf("Cannot start RFCOMM 0x%02x\n",result); }
        break;
      }
      case RFCOMM_EVENT_CHANNEL_OPENED:
        opening=false;
        if (rfcomm_event_channel_opened_get_status(packet)==ERROR_CODE_SUCCESS) {
          rfcomm_cid=rfcomm_event_channel_opened_get_rfcomm_cid(packet);
          tx_sequence=0;
          connected_ms=millis();
          Serial.printf("RFCOMM connected, MTU %u\n",rfcomm_event_channel_opened_get_max_frame_size(packet));
          version_probe_pending=true;
          pump_outbound();
        } else Serial.printf("RFCOMM open failed 0x%02x\n",rfcomm_event_channel_opened_get_status(packet));
        break;
      case RFCOMM_EVENT_CAN_SEND_NOW:
        can_send_requested=false;
        if (closing || reconnect_needed) break;
        if (out_count && rfcomm_cid) {
          OutFrame &f=outq[out_head];
          uint8_t status=rfcomm_send(rfcomm_cid,f.bytes,f.len);
          if (status) {
            // Try transient congestion from loop(), without recursive callbacks.
            if (status!=BTSTACK_ACL_BUFFERS_FULL) {
              Serial.printf("RFCOMM write failed 0x%02x\n",status);
              reconnect_needed=true;
            }
            break;
          }
          if (delivery==Delivery::Queued && f.bytes[2]==3 && f.bytes[3]==notify_sequence)
            delivery=Delivery::Written;
          out_head=(out_head+1)&3;
          --out_count;
          pump_outbound();
        } else if (version_probe_pending && rfcomm_cid) {
          static uint8_t version[] = {0xBA,0xDC,0xFE,0x00,0xC0,0x03,0x00,0x00,0x00,0x00,0xEF};
          uint8_t status=rfcomm_send(rfcomm_cid,version,sizeof(version));
          if (status==ERROR_CODE_SUCCESS) version_probe_pending=false;
          else if (status!=BTSTACK_ACL_BUFFERS_FULL) reconnect_needed=true;
        }
        break;
      case RFCOMM_EVENT_CHANNEL_CLOSED:
        if (delivery==Delivery::Written) {
          // The band may already have displayed it. Never replay blindly.
          Serial.println("Link closed before ACK, delivery unknown");
          delivery=Delivery::Complete;
        } else if (delivery==Delivery::Queued) {
          delivery=Delivery::Idle;  // Retain the unsent head for the new session.
        }
        closing=false; reconnect_needed=false;
        proof_sent=false; version_probe_pending=false; opening=false;
        rfcomm_cid=0; authenticated=false; session_started=false; v1_done=false; rxused=0;
        out_head=out_tail=out_count=0; can_send_requested=false;
        Serial.println("RFCOMM closed"); break;
    }
  } else if (type==RFCOMM_DATA_PACKET) {
    if (size>sizeof(rxbuf)-rxused) { rxused=0; Serial.println("RX buffer reset"); return; }
    memcpy(rxbuf+rxused,packet,size); rxused+=size; parse_stream();
  }
}

// Called from loop() with the Bluetooth lock held. Keep processing UART
// while waiting for a link, the post-pairing delay or an SPP acknowledgment.
static void service_band() {
  uint32_t now=millis();
  if (delivery==Delivery::Complete) {
    inbox.pop();
    delivery=Delivery::Idle;
  }
  if (!rfcomm_cid) {
    if (now-last_attempt_ms>=10000) start_sdp_query();
    return;
  }
  if (closing) return;
  if ((!authenticated && now-connected_ms>=link_timeout_ms) ||
      (delivery!=Delivery::Idle && now-queued_ms>=ack_timeout_ms)) {
    Serial.println("Band response timeout, reconnecting");
    reconnect_needed=true;
  }
  if (reconnect_needed) {
    closing=true;
    if (rfcomm_disconnect(rfcomm_cid)) closing=false;
    return;
  }
  pump_outbound();
  // Let the band return to the watch face after pairing.
  if (authenticated && !out_count && now-authenticated_ms>=4000) send_notification();
}

void setup() {
  Serial.begin(115200);
  Serial1.setRX(uart_rx_pin);
  Serial1.setTX(UART_PIN_NOT_DEFINED);
  Serial1.setFIFOSize(4096);
  Serial1.begin(uart_baud, SERIAL_8N1);
  gpio_pull_up(uart_rx_pin);  // UART idle is high even when the wire is absent.
  build_time=sketch_time();
  Serial.println("Pico 2 W UART0 to Smart Band 11");
  static const uint8_t blank[16] = {};
  if (!memcmp(band_addr, blank, 6) || !memcmp(BAND11_AUTH_KEY, blank, 16)) {
    while (true) {
      Serial.println("Set your address and key in band11_config.h before using the sender.");
      delay(5000);
    }
  }
  Serial.printf("Band: %s\n",bd_addr_to_str(band_addr));
  gap_ssp_set_io_capability(SSP_IO_CAPABILITY_NO_INPUT_NO_OUTPUT);
  gap_ssp_set_auto_accept(false);
  BTstack.setup("Pico2W Band Sender");
  rfcomm_init(); sdp_client_init();
  static btstack_packet_callback_registration_t callback;
  callback.callback=&packet_handler; hci_add_event_handler(&callback);
  if (hci_get_state()==HCI_STATE_WORKING) { stack_ready=true; start_sdp_query(); }
}
void loop() {
  inbox.poll();
  BTstack.loop();
  {
    BluetoothLock lock;
    service_band();
    uint32_t now=millis();
    if (now-last_heartbeat_ms>=10000) {
      last_heartbeat_ms=now;
      Serial.printf("UART0 GP%u %lu 8N1, band %s, pending %u\n", uart_rx_pin,
                    (unsigned long)uart_baud, authenticated?"ready":"waiting",(unsigned)inbox.size());
    }
  }
  delay(1);
}
