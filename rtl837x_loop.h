#ifndef _RTL837X_LOOP_H_
#define _RTL837X_LOOP_H_

#include <stdbool.h>
#include <stdint.h>

#define LOOP_DEFAULT_INTERVAL_S	2
#define LOOP_MIN_INTERVAL_S	1
#define LOOP_MAX_INTERVAL_S	65

extern __xdata bool loop_enabled;
extern __xdata uint16_t loop_probe_ports;
extern __xdata uint16_t loop_blocked_ports;
extern __xdata uint16_t loop_detect_count;
extern __xdata uint8_t loop_last_rx_port;
extern __xdata uint16_t loop_interval_s;

void loop_init(void) __banked;
void loop_tick(void) __banked;
bool loop_set_port(uint8_t port, bool enabled) __banked __reentrant;
bool loop_set_enabled(bool enabled) __banked __reentrant;
bool loop_set_interval(uint16_t seconds) __banked __reentrant;
bool loop_set_mac(const __xdata uint8_t *mac) __banked;
bool loop_set_port_mask(const __xdata uint8_t *mask, uint8_t length) __banked;
bool loop_asic_available(void) __banked;
bool loop_clear_port(uint8_t port) __banked;
bool loop_clear_all(void) __banked;

#endif
