// SPDX-License-Identifier: AGPL-3.0-or-later
#pragma once

#include "Console.h"
#include <hardware/gpio.h>
#include <hardware/structs/io_bank0.h>
#include <hardware/structs/pads_bank0.h>

// Do not use pinMode or digitalRead. Sampling the registers leaves UART0,
// the wireless chip's pins and any other peripherals configured as they were.
static void dumpGpio(const char *arg) {
  static const char *const functions[] = {
    "HSTX", "SPI", "UART", "I2C", "PWM", "SIO", "PIO0", "PIO1",
    "PIO2", "CLK/DBG", "USB", "UART_AUX"
  };
  unsigned first = 0, last = 29;
  if (*arg) {
    char *end;
    long pin = strtol(arg, &end, 10);
    if (*end || pin < 0 || pin > 29) {
      console.print("Usage: gpio [0-29]");
      return;
    }
    first = last = (unsigned)pin;
  }
  console.print("Pin   Function   Input  Drive  Pull");
  for (unsigned pin = first; pin <= last; ++pin) {
    unsigned fn = gpio_get_function(pin);
    uint32_t status = io_bank0_hw->io[pin].status;
    uint32_t pad = pads_bank0_hw->io[pin];
    bool input = pad & PADS_BANK0_GPIO0_IE_BITS;
    bool output = (status & IO_BANK0_GPIO0_STATUS_OETOPAD_BITS) &&
                  !(pad & PADS_BANK0_GPIO0_OD_BITS);
    bool high = status & IO_BANK0_GPIO0_STATUS_INFROMPAD_BITS;
    bool drivenHigh = status & IO_BANK0_GPIO0_STATUS_OUTTOPAD_BITS;
    bool up = gpio_is_pulled_up(pin), down = gpio_is_pulled_down(pin);
    console.print("GP%-2u  %-9s  %-5s  %-5s  %s%s", pin,
                  fn < 12 ? functions[fn] : fn == GPIO_FUNC_NULL ? "none" : "other",
                  input ? (high ? "1" : "0") : "-",
                  output ? (drivenHigh ? "1" : "0") : "-",
                  up ? (down ? "both" : "up") : down ? "down" : "none",
                  pin == 1 ? "  UART0 RX" : "");
  }
}
