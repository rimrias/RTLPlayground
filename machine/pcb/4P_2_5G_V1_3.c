#define MACHINE_CHIPSET RTL8372
#include "machine_defs.h"

/* Lianguo LG-SG13P-2.5G: 4x 2.5G copper (2x data + PoE-in + PoE-out), no SFP.
 * Based on PCB_SWTG024AS_V2_0_17452__UNMANAGED with SFP support removed
 * (floating SFP-detect GPIOs can stall boot) and flash_sio enabled
 * (W25Q40 does not come up in DIO mode on this board).
 *
 * LED map measured on hardware (mux port number = WebUI port number + 3):
 *   pin10 (LED_10, chip pin 26) = D8  PoE-out (mux port 4)
 *   pin15 (LED_15, chip pin 25) = D11 LAN1    (mux port 5)
 *   pin21 (LED_21, chip pin 27) = D13 LAN2    (mux port 6)
 *   pin25 (LED_25, chip pin 86) = D16 PoE-in  (mux port 7)
 * All port LEDs: any-speed LINK solid + ACT blink. Unused mux entries point
 * at port 8 (SerDes, always down) so they stay dark; 0x3f is NOT a clean
 * "off" on this chip.
 * IO_EN for the four pins is set in machine_custom_init because
 * leds_setup() only manages pins 27-29. */
__code const struct machine machine = {
 MACHINE_COMMON_SETTING,
 .log_to_phys_port = {NOP, NOP, NOP, NOP, 1, 2, 3, 4, NOP},
 .sds_settings[0].usage = SDS_UNUSED,
 .sds_settings[1].usage = SDS_UNUSED,
 .reset_pin = GPIO_NA,
 /* single red SYS LED: solid while powered, PoE-in or Type-C */
 .high_leds = { .mux = LED_27 | LED_29, .enable = LED_28_SYS | LED_29 },
 .port_led_set = { 0, 0, 0, 0, 0, 0, 0, 0, 0},
 .led_sets = {
  { /* RJ45 ports (D8/D11/D13/D16): single Green LED per port,
       all flash once upon boot,
       any-speed LINK solid, ACT blink */
   LEDS_2G5 | LEDS_TWO_PAIR_1G | LEDS_1G | LEDS_500M | LEDS_100M | LEDS_10M | LEDS_LINK | LEDS_ACT,
   LEDS_2G5 | LEDS_TWO_PAIR_1G | LEDS_1G | LEDS_500M | LEDS_100M | LEDS_10M | LEDS_LINK | LEDS_ACT,
   LEDS_2G5 | LEDS_TWO_PAIR_1G | LEDS_1G | LEDS_500M | LEDS_100M | LEDS_10M | LEDS_LINK | LEDS_ACT,
   LEDS_2G5 | LEDS_TWO_PAIR_1G | LEDS_1G | LEDS_500M | LEDS_100M | LEDS_10M | LEDS_LINK | LEDS_ACT,
  }, {
   0, 0, 0, 0,
  },
 },
 .led_mux_custom = 1,
 .led_mux = {
  0x20, 0x20, 0x20, 0x20, 0x20, /* pins 0-4: unused -> port8 (dark) */
  0x20, 0x20, 0x20, 0x20, 0x20, /* pins 5-9: unused */
  0x10, 0x20, 0x20, 0x20, 0x20, /* pin10 = D8  PoE-out (mux port 4) */
  0x14, 0x20, 0x20, 0x20, 0x20, /* pin15 = D11 LAN1    (mux port 5) */
  0x20, 0x18, 0x20, 0x20, 0x20, /* pin21 = D13 LAN2    (mux port 6) */
  0x1c, 0x20, 0x20,  /* pin25 = D16 PoE-in  (mux port 7) */
 },
 .flash_sio = 1,
};

MACHINE_CUSTOM_INIT(
 /* leds_setup() only touches IO_EN bits 27-29; enable our four LED pins */
 reg_bit_set(RTL837X_REG_LED_GLB_IO_EN, 10);
 reg_bit_set(RTL837X_REG_LED_GLB_IO_EN, 15);
 reg_bit_set(RTL837X_REG_LED_GLB_IO_EN, 21);
 reg_bit_set(RTL837X_REG_LED_GLB_IO_EN, 25);
)
