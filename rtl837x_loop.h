#ifndef _RTL837X_LOOP_H_
#define _RTL837X_LOOP_H_

#include <stdbool.h>
#include <stdint.h>

#define LOOP_MAC_LAST		0x0f
#define LOOP_ETHERTYPE		0x9000
#define LOOP_VERSION		2
#define LOOP_DEFAULT_INTERVAL_S	2
#define LOOP_INTERVAL_TICKS	(LOOP_DEFAULT_INTERVAL_S * SYS_TICK_HZ)
#define LOOP_MIN_INTERVAL_S	1
#define LOOP_MAX_INTERVAL_S	32767
#define LOOP_MAX_ASIC_INTERVAL_S	65
#define LOOP_MAX_RECOVERY_S	255
#define LOOP_TOKEN_LENGTH	4
#define LOOP_TX_MAGIC0		0x52
#define LOOP_TX_MAGIC1		0x54
#define LOOP_TX_MAGIC2		0x4c
#define LOOP_TX_MAGIC3		0x50

enum loop_backend {
	LOOP_BACKEND_SOFTWARE = 0,
	LOOP_BACKEND_ASIC_RLDP
};

extern __xdata bool loop_enabled;
extern __xdata enum loop_backend loop_backend;
extern __xdata uint16_t loop_probe_ports;
extern __xdata uint16_t loop_blocked_ports;
extern __xdata uint16_t loop_detect_count;
extern __xdata uint8_t loop_last_tx_port;
extern __xdata uint8_t loop_last_rx_port;
extern __xdata uint16_t loop_interval_s;
extern __xdata uint8_t loop_recovery_s;

void loop_init(void) __banked;
void loop_tick(void) __banked;
bool loop_in(void) __banked;
bool loop_set_port(uint8_t port, bool enabled) __banked;
bool loop_set_enabled(bool enabled) __banked;
bool loop_set_backend(enum loop_backend backend) __banked;
bool loop_set_interval(uint16_t seconds) __banked __reentrant;
bool loop_set_recovery(uint8_t seconds) __banked;
bool loop_asic_available(void) __banked;
void loop_reconfigure(void) __banked;
bool loop_clear_port(uint8_t port) __banked;
bool loop_clear_all(void) __banked;

#endif
