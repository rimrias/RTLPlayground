#define MACHINE_CHIPSET RTL8372
#include "machine_defs.h"
#include "rtl837x_phy.h"

__code const struct phy_settings_rtl8261be rtl8261be_settings = {
	.serdes_hso_inv = true,
	.serdes_hsi_inv = false,
};

__code const struct machine machine = {
    MACHINE_COMMON_SETTING,
    .mac_flash_offset = 0x1FC000,
    .log_to_phys_port = {NOP, NOP, NOP, 6, 1, 2, 3, 4, 5},
    // 10GBASE-T port
    .sds_settings[0] = EPHY_RTL8261BE(PHY_ADDR_RTL8261BE_MAC3_DEFAULT, GPIO_NA, rtl8261be_settings),

    // SFP+ port
    .sds_settings[1].usage = SDS_SFP,
    .sds_settings[1].sds_settings_t.sfp.pin_detect = GPIO30_ACL_BIT3_EN,
    .sds_settings[1].sds_settings_t.sfp.pin_los = GPIO37,
    .sds_settings[1].sds_settings_t.sfp.pin_tx_disable = GPIO_NA,
    .sds_settings[1].sds_settings_t.sfp.i2c = I2CBUS( GPIO39_I2C_SDA4, GPIO40_I2C_SCL3_MDC1 ),
    .reset_pin = GPIO54_ACL_BIT2_EN,
    .high_leds = { .mux = LED_28_SYS | LED_29, .enable = LED_28_SYS | LED_29 },
    .port_led_set = { 0, 0, 0, 1, 0, 0, 0, 0, 1 },
    .led_sets = {
        { /* RJ45: Yellow */
            LEDS_2G5 | LEDS_1G | LEDS_100M | LEDS_10M | LEDS_LINK | LEDS_ACT,
            /* Green */
            LEDS_2G5 | LEDS_LINK,
            /* Orange */
            LEDS_1G | LEDS_100M | LEDS_10M | LEDS_LINK,
            0,
        }, { /* RJ45_10G: Yellow */
            LEDS_10G | LEDS_5G | LEDS_2G5 | LEDS_1G | LEDS_100M | LEDS_10M | LEDS_LINK | LEDS_ACT,
            /* Green */
            LEDS_10G | LEDS_LINK, // Green
            /* Orange */
            LEDS_5G | LEDS_2G5 | LEDS_LINK,
            0,
        },
    },
    .led_mux_custom = 0,
};
