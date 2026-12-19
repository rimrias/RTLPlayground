#ifndef _DHCPD_H_
#define _DHCPD_H_

#include <stdbool.h>
#include <stdint.h>

struct uip_udp_conn;

#define DHCPD_MAX_LEASES	32
#define DHCPD_DEFAULT_LEASE	3600UL
#define DHCPD_SERVER_PORT	67
#define DHCPD_CLIENT_PORT	68
#define DHCPD_OFFER_TIME	60
#define DHCPD_DECLINE_TIME	300

#define DHCPD_OFF	0
#define DHCPD_READY	1

#define DHCPD_LEASE_FREE	0
#define DHCPD_LEASE_OFFERED	1
#define DHCPD_LEASE_BOUND	2
#define DHCPD_LEASE_DECLINED	3

struct dhcpd_lease {
	uint8_t mac[6];
	uint8_t ip[4];
	uint32_t xid;
	uint32_t remaining;
	uint8_t state;
};

struct dhcpd_state_t {
	uint8_t enabled;
	uint8_t configured;
	uint8_t pool_start[4];
	uint8_t pool_end[4];
	uint8_t netmask[4];
	uint8_t gateway[4];
	uint8_t dns1[4];
	uint8_t dns2[4];
	uint32_t lease_time;
	struct dhcpd_lease leases[DHCPD_MAX_LEASES];
	__xdata struct uip_udp_conn *conn;
};

extern __xdata struct dhcpd_state_t dhcpd_state;
extern __xdata bool dhcpd_output_unicast;
extern __xdata uint8_t dhcpd_output_mac[6];
extern __xdata uint8_t dhcpd_output_ip[4];

void dhcpd_init(void) __banked __reentrant;
void dhcpd_sync_defaults(void) __banked __reentrant;
bool dhcpd_start(void) __banked __reentrant;
void dhcpd_stop(void) __banked __reentrant;
void dhcpd_tick(void) __banked __reentrant;
void dhcpd_callback(uint16_t lport) __banked __reentrant;
bool dhcpd_pool_set(__xdata uint8_t *start, __xdata uint8_t *end) __banked __reentrant;
bool dhcpd_lease_set(uint32_t seconds) __banked __reentrant;
bool dhcpd_netmask_set(__xdata uint8_t *ip) __banked __reentrant;
bool dhcpd_gateway_set(__xdata uint8_t *ip) __banked __reentrant;
bool dhcpd_dns_set(__xdata uint8_t *primary, __xdata uint8_t *secondary) __banked __reentrant;
void dhcpd_clear_all(void) __banked __reentrant;
bool dhcpd_clear_mac(__xdata uint8_t *mac) __banked __reentrant;
uint8_t dhcpd_lease_count(void) __banked __reentrant;
bool dhcpd_valid_config(void) __banked __reentrant;
void dhcpd_status(void) __banked __reentrant;
void dhcpd_leases_show(void) __banked __reentrant;

#endif
