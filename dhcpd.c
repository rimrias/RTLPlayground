#pragma codeseg BANK3
#pragma constseg BANK3

#include <stdint.h>
#include "rtl837x_common.h"
#include "rtl837x_port.h"
#include "rtl837x_sfr.h"
#include "dhcp.h"
#include "dhcpd.h"
#include "dns.h"
#include "timer.h"
#include "uip.h"
#include "uip/uip.h"
#include "uip/uip_arp.h"

#define DHCP_HW_TYPE_ETH	1
#define DHCP_BOOTREQUEST	1
#define DHCP_BOOTREPLY		2
#define DHCP_OPT_SUBNET		1
#define DHCP_OPT_ROUTER		3
#define DHCP_OPT_DNS		6
#define DHCP_OPT_REQUEST_IP	50
#define DHCP_OPT_LEASE		51
#define DHCP_OPT_MSG_TYPE	53
#define DHCP_OPT_SERVER_ID	54
#define DHCP_OPT_END		255
#define DHCP_OPT_PAD		0
#define DHCP_OPT_VENDOR		43

#define DHCP_DISCOVER		1
#define DHCP_OFFER		2
#define DHCP_REQUEST		3
#define DHCP_DECLINE		4
#define DHCP_ACK		5
#define DHCP_NAK		6
#define DHCP_RELEASE		7

struct dhcpd_pkt {
	uint8_t op;
	uint8_t htype;
	uint8_t hlen;
	uint8_t hops;
	uint32_t xid;
	uint16_t secs;
	uint16_t flags;
	uint8_t ciaddr[4];
	uint8_t yiaddr[4];
	uint8_t siaddr[4];
	uint8_t giaddr[4];
	uint8_t chaddr[16];
	uint8_t sname[64];
	uint8_t file[128];
	uint8_t cookie[4];
};

#define DHCPD_P ((__xdata struct dhcpd_pkt *)uip_appdata)
#define DHCPD_OPT ((__xdata uint8_t *)uip_appdata + sizeof(struct dhcpd_pkt))

__xdata struct dhcpd_state_t dhcpd_state;
__xdata struct dhcpd_config dhcpd_config = {
	.lease_hi = DHCPD_DEFAULT_LEASE >> 8,
	.lease_lo = DHCPD_DEFAULT_LEASE & 0xff,
	.first = 100,
	.count = DHCPD_POOL_DEFAULT
};
__xdata uint8_t dhcpd_option43_len;
__xdata uint16_t dhcpd_vlan;
__xdata bool dhcpd_output_unicast;
__xdata uint8_t dhcpd_output_mac[6];
__xdata uint8_t dhcpd_output_ip[4];

extern __xdata struct dhcp_state dhcp_state;
extern __xdata uip_ipaddr_t uip_hostaddr, uip_draddr, uip_netmask;
extern __xdata uint8_t sfr_data[4];
extern __xdata uint16_t management_vlan, rx_packet_vlan;

static __xdata struct timer dhcpd_second;
static __xdata uip_ipaddr_t dhcpd_broadcast;
static __xdata uip_ipaddr_t dhcpd_saved_host;
static __xdata uip_ipaddr_t dhcpd_host;

#define DHCPD_IP_EQUAL(a,b) ((a)[0] == (b)[0] && (a)[1] == (b)[1] && \
			      (a)[2] == (b)[2] && (a)[3] == (b)[3])
#define DHCPD_IP_ZERO(ip) (!((ip)[0] | (ip)[1] | (ip)[2] | (ip)[3]))
#define DHCPD_MAC_EQUAL(a,b) ((a)[0] == (b)[0] && (a)[1] == (b)[1] && \
			       (a)[2] == (b)[2] && (a)[3] == (b)[3] && \
			       (a)[4] == (b)[4] && (a)[5] == (b)[5])

static bool dhcpd_has_ip(const __xdata uint8_t *address) __reentrant
{
	return address[0] | address[1] | address[2] | address[3];
}

static const __xdata uint8_t *dhcpd_address(const __xdata struct dhcpd_config *config) __reentrant
{
	if (dhcpd_has_ip(config->address))
		return config->address;
	return (const __xdata uint8_t *)uip_hostaddr;
}

static const __xdata uint8_t *dhcpd_gateway(const __xdata struct dhcpd_config *config) __reentrant
{
	if (dhcpd_has_ip(config->gateway))
		return config->gateway;
	return (const __xdata uint8_t *)uip_draddr;
}

static uint16_t dhcpd_lease_seconds(void) __reentrant
{
	return ((uint16_t)dhcpd_config.lease_hi << 8) | dhcpd_config.lease_lo;
}

static uint16_t dhcpd_config_vlan(void) __reentrant
{
	return ((uint16_t)dhcpd_config.vlan_hi << 8) | dhcpd_config.vlan_lo;
}

static bool dhcpd_address_valid(const __xdata uint8_t *address) __reentrant
{
	return address[0] && address[0] < 224 && address[3] && address[3] != 255;
}

static void dhcpd_output(void) __reentrant
{
	uint16_t saved_vlan = management_vlan;

	management_vlan = dhcpd_vlan;
	tcpip_output();
	management_vlan = saved_vlan;
}

static bool dhcpd_pool_valid(const __xdata struct dhcpd_config *config) __reentrant
{
	static const __xdata uint8_t * __xdata address, * __xdata gateway;
	static __xdata uint16_t last;
	static __xdata uint8_t reserved;

	if (!config->first || !config->count
	    || config->count > 255 - config->first)
		return false;

	address = dhcpd_address(config);
	gateway = dhcpd_gateway(config);
	last = (uint16_t)config->first + config->count - 1;
	if (!dhcpd_address_valid(address))
		return false;
	if (dhcpd_has_ip(config->gateway)
	    && (!dhcpd_address_valid(gateway)
		|| memcmp(address, gateway, 3) || DHCPD_IP_EQUAL(address, gateway)))
		return false;

	reserved = address[3] >= config->first && address[3] <= last;
	if (!memcmp(address, gateway, 3) && address[3] != gateway[3]
	    && gateway[3] >= config->first && gateway[3] <= last)
		reserved++;
	return config->count > reserved;
}

static uint8_t dhcpd_gateway_slot_state(
	const __xdata struct dhcpd_config *config,
	const __xdata uint8_t *gateway,
	__xdata uint8_t *slot) __reentrant
{
	static const __xdata uint8_t * __xdata address;
	static __xdata uint16_t last;

	address = dhcpd_address(config);
	last = (uint16_t)config->first + config->count - 1;
	if (memcmp(gateway, address, 3) || gateway[3] < config->first
	    || gateway[3] > last)
		return DHCPD_LEASE_FREE;
	*slot = gateway[3] - config->first;
	return dhcpd_state.leases[*slot].state;
}

static bool dhcpd_pool_range_valid(const __xdata uint8_t *start,
				   const __xdata uint8_t *end) __reentrant
{
	static const __xdata uint8_t * __xdata address;
	static __xdata uint16_t count;

	address = dhcpd_address(&dhcpd_config);
	if (memcmp(start, address, 3) || memcmp(end, address, 3)
	    || !start[3] || !end[3] || end[3] < start[3])
		return false;
	count = (uint16_t)end[3] - start[3] + 1;
	return count && count <= DHCPD_POOL_MAX;
}

static void dhcpd_print_ip(__xdata uint8_t *ip) __reentrant
{
	itoa(ip[0]); write_char('.');
	itoa(ip[1]); write_char('.');
	itoa(ip[2]); write_char('.');
	itoa(ip[3]);
}

static void dhcpd_print_mac(__xdata uint8_t *mac) __reentrant
{
	static __xdata uint8_t i;
	for (i = 0; i < 6; i++) {
		print_byte(mac[i]);
		if (i != 5)
			write_char(':');
	}
}

void dhcpd_clear_all(void) __banked __reentrant
{
	memset(dhcpd_state.leases, 0, sizeof(dhcpd_state.leases));
}

bool dhcpd_clear_mac(__xdata const uint8_t *mac) __banked __reentrant
{
	static __xdata int16_t i;
	for (i = 0; i < DHCPD_POOL_MAX; i++) {
		if (dhcpd_state.leases[i].state != DHCPD_LEASE_FREE
		    && DHCPD_MAC_EQUAL(dhcpd_state.leases[i].mac, mac)) {
			memset(&dhcpd_state.leases[i], 0, sizeof(struct dhcpd_lease));
			return true;
		}
	}
	return false;
}

uint8_t dhcpd_lease_count(void) __banked __reentrant
{
	static __xdata uint8_t count;
	static __xdata uint16_t i;
	count = 0;
	for (i = 0; i < DHCPD_POOL_MAX; i++)
		if (dhcpd_state.leases[i].state != DHCPD_LEASE_FREE)
			count++;
	return count;
}

static uint8_t dhcpd_hex(uint8_t ch) __reentrant
{
	if (ch >= '0' && ch <= '9')
		return ch - '0';
	ch |= 0x20;
	return ch >= 'a' && ch <= 'f' ? ch - 'a' + 10 : 255;
}

bool dhcpd_configure(__xdata const uint8_t *encoded) __banked __reentrant
{
	static __xdata struct dhcpd_config candidate;
	static const __xdata uint8_t * __xdata input;
	static __xdata uint8_t length;
	static __xdata uint8_t hi;
	static __xdata uint8_t lo;
	static __xdata uint16_t i;
	static __xdata uint16_t vlan;
	static __xdata bool pool_changed;
	static __xdata bool gateway_changed;
	static __xdata uint8_t old_gateway[4];
	static __xdata uint8_t gateway_slot;
	static __xdata uint8_t gateway_lease_state;

	memset(&candidate, 0, sizeof(candidate));
	memcpy(old_gateway, dhcpd_gateway(&dhcpd_config), 4);
	input = encoded;
	length = 0;
	while (*input && *input != ' ') {
		if (length == sizeof(candidate))
			return false;
		hi = dhcpd_hex(*input++);
		if (!*input)
			return false;
		lo = dhcpd_hex(*input++);
		if (hi > 15 || lo > 15)
			return false;
		((__xdata uint8_t *)&candidate)[length++] = (hi << 4) | lo;
	}

	vlan = ((uint16_t)candidate.vlan_hi << 8) | candidate.vlan_lo;
	if (length < DHCPD_CONFIG_HEADER || vlan > 4094
	    || (!candidate.lease_hi && !candidate.lease_lo)
	    || candidate.option43_mode > 2
	    || (!!candidate.option43_mode != (length > DHCPD_CONFIG_HEADER))
	    || length > DHCPD_CONFIG_HEADER + DHCPD_OPTION43_MAX
	    || !dhcpd_pool_valid(&candidate))
		return false;
	if (candidate.option43_mode == 2) {
		for (i = 0; i < length - DHCPD_CONFIG_HEADER; i++)
			if (candidate.option43[i] < 32 || candidate.option43[i] > 126)
				return false;
	}
	if (dhcpd_state.enabled
	    && (candidate.first != dhcpd_config.first
		|| candidate.count != dhcpd_config.count
		|| vlan != dhcpd_config_vlan()
		|| memcmp(candidate.address, dhcpd_config.address, 4)))
		return false;

	pool_changed = candidate.first != dhcpd_config.first
		    || candidate.count != dhcpd_config.count
		    || vlan != dhcpd_config_vlan()
		    || memcmp(candidate.address, dhcpd_config.address, 4);
	gateway_changed = memcmp(old_gateway, dhcpd_gateway(&candidate), 4);
	gateway_lease_state = DHCPD_LEASE_FREE;
	if (!pool_changed && gateway_changed) {
		gateway_lease_state = dhcpd_gateway_slot_state(
			&candidate, dhcpd_gateway(&candidate), &gateway_slot);
		if (gateway_lease_state == DHCPD_LEASE_BOUND
		    || gateway_lease_state == DHCPD_LEASE_DECLINED)
			return false;
	}
	memset(&dhcpd_config, 0, sizeof(dhcpd_config));
	memcpy(&dhcpd_config, &candidate, length);
	dhcpd_option43_len = length - DHCPD_CONFIG_HEADER;
	if (pool_changed)
		dhcpd_clear_all();
	else if (gateway_changed && gateway_lease_state == DHCPD_LEASE_OFFERED)
		memset(&dhcpd_state.leases[gateway_slot], 0,
		       sizeof(struct dhcpd_lease));
	return true;
}

bool dhcpd_set_pool(uint8_t first, uint8_t count) __banked __reentrant
{
	static __xdata uint8_t old_first, old_count;
	static __xdata bool valid;

	if (dhcpd_state.enabled)
		return false;
	old_first = dhcpd_config.first;
	old_count = dhcpd_config.count;
	dhcpd_config.first = first;
	dhcpd_config.count = count;
	valid = dhcpd_pool_valid(&dhcpd_config);
	if (!valid) {
		dhcpd_config.first = old_first;
		dhcpd_config.count = old_count;
		return false;
	}
	if (first != old_first || count != old_count)
		dhcpd_clear_all();
	return true;
}

bool dhcpd_pool_set(__xdata uint8_t *start, __xdata uint8_t *end) __banked __reentrant
{
	if (!dhcpd_pool_range_valid(start, end))
		return false;
	return dhcpd_set_pool(start[3], (uint16_t)end[3] - start[3] + 1);
}

bool dhcpd_netmask_set(__xdata uint8_t *ip) __banked __reentrant
{
	static __xdata uint8_t netmask24[4] = { 255, 255, 255, 0 };
	if (!DHCPD_IP_EQUAL(ip, netmask24)
	    || !DHCPD_IP_EQUAL((__xdata uint8_t *)uip_netmask, netmask24))
		return false;
	return true;
}

bool dhcpd_gateway_set(__xdata uint8_t *ip) __banked __reentrant
{
	static const __xdata uint8_t * __xdata address;
	static __xdata uint8_t old_setting[4], old_gateway[4];
	static __xdata uint8_t gateway_slot;
	static __xdata uint8_t gateway_lease_state;

	address = dhcpd_address(&dhcpd_config);
	if (dhcpd_has_ip(ip)
	    && (!dhcpd_address_valid(ip) || memcmp(address, ip, 3)
		|| DHCPD_IP_EQUAL(address, ip)))
		return false;
	memcpy(old_setting, dhcpd_config.gateway, 4);
	memcpy(old_gateway, dhcpd_gateway(&dhcpd_config), 4);
	memcpy(dhcpd_config.gateway, ip, 4);
	if (!dhcpd_pool_valid(&dhcpd_config)) {
		memcpy(dhcpd_config.gateway, old_setting, 4);
		return false;
	}
	if (memcmp(old_gateway, dhcpd_gateway(&dhcpd_config), 4)) {
		gateway_lease_state = dhcpd_gateway_slot_state(
			&dhcpd_config, dhcpd_gateway(&dhcpd_config), &gateway_slot);
		if (gateway_lease_state == DHCPD_LEASE_BOUND
		    || gateway_lease_state == DHCPD_LEASE_DECLINED) {
			memcpy(dhcpd_config.gateway, old_setting, 4);
			return false;
		}
		if (gateway_lease_state == DHCPD_LEASE_OFFERED)
			memset(&dhcpd_state.leases[gateway_slot], 0,
			       sizeof(struct dhcpd_lease));
	}
	return true;
}

bool dhcpd_dns_set(__xdata uint8_t *primary, __xdata uint8_t *secondary) __banked __reentrant
{
	memcpy(dhcpd_config.dns[0], primary, 4);
	memcpy(dhcpd_config.dns[1], secondary, 4);
	return true;
}

bool dhcpd_lease_set(uint32_t seconds) __banked __reentrant
{
	if (!seconds || seconds > 0xffff)
		return false;
	dhcpd_config.lease_hi = seconds >> 8;
	dhcpd_config.lease_lo = seconds;
	return true;
}

void dhcpd_service_address(__xdata uint8_t *address) __banked __reentrant
{
	if (dhcpd_state.enabled)
		memcpy(address, dhcpd_host, 4);
	else
		memcpy(address, dhcpd_address(&dhcpd_config), 4);
}

void dhcpd_lease_address(uint8_t slot, __xdata uint8_t *address) __banked __reentrant
{
	static __xdata uint8_t service[4];
	dhcpd_service_address(service);
	memcpy(address, service, 3);
	address[3] = dhcpd_config.first + slot;
}

void dhcpd_init(void) __banked __reentrant
{
	memset(&dhcpd_state, 0, sizeof(dhcpd_state));
	memset(&dhcpd_config, 0, sizeof(dhcpd_config));
	dhcpd_config.lease_hi = DHCPD_DEFAULT_LEASE >> 8;
	dhcpd_config.lease_lo = DHCPD_DEFAULT_LEASE & 0xff;
	dhcpd_config.first = 100;
	dhcpd_config.count = DHCPD_POOL_DEFAULT;
	dhcpd_option43_len = 0;
	dhcpd_vlan = 0;
	dhcpd_output_unicast = false;
	memset(dhcpd_output_mac, 0, sizeof(dhcpd_output_mac));
	memset(dhcpd_output_ip, 0, sizeof(dhcpd_output_ip));
	timer_set(&dhcpd_second, SYS_TICK_HZ);
}

bool dhcpd_valid_config(void) __banked __reentrant
{
	static __xdata uint8_t netmask24[4] = { 255, 255, 255, 0 };
	static __xdata uint16_t vlan;

	vlan = dhcpd_config_vlan();
	if (!vlan)
		vlan = management_vlan;
	if (!vlan
	    || !DHCPD_IP_EQUAL((__xdata uint8_t *)uip_netmask, netmask24)
	    || !dhcpd_lease_seconds() || !dhcpd_pool_valid(&dhcpd_config))
		return false;
	if (!dhcpd_address_valid(dhcpd_address(&dhcpd_config)))
		return false;
	if (vlan_get(vlan) < 0)
		return false;
	return (sfr_data[0] & 0x02) != 0;
}

bool dhcpd_start(void) __banked __reentrant
{
	static __xdata uint16_t vlan;
	static const __xdata uint8_t * __xdata address;
	static __xdata uint8_t gateway_slot;
	static __xdata uint8_t gateway_lease_state;

	if (dhcpd_state.enabled && dhcpd_valid_config())
		return true;
	if (dhcpd_state.enabled || dhcp_state.state != DHCP_OFF)
		return false;
	vlan = dhcpd_config_vlan();
	if (!vlan)
		vlan = management_vlan;
	address = dhcpd_address(&dhcpd_config);
	if (!vlan || !dhcpd_valid_config()
	    || (vlan == management_vlan && memcmp(address, uip_hostaddr, 4)))
		return false;
	gateway_lease_state = dhcpd_gateway_slot_state(
		&dhcpd_config, dhcpd_gateway(&dhcpd_config), &gateway_slot);
	if (gateway_lease_state == DHCPD_LEASE_BOUND
	    || gateway_lease_state == DHCPD_LEASE_DECLINED)
		return false;
	if (gateway_lease_state == DHCPD_LEASE_OFFERED)
		memset(&dhcpd_state.leases[gateway_slot], 0,
		       sizeof(struct dhcpd_lease));
	uip_ipaddr(dhcpd_broadcast, 255, 255, 255, 255);
	dhcpd_state.conn = uip_udp_new(&dhcpd_broadcast, HTONS(DHCPD_CLIENT_PORT));
	if (!dhcpd_state.conn)
		return false;
	uip_udp_bind(dhcpd_state.conn, HTONS(DHCPD_SERVER_PORT));
	if (dhcpd_vlan != vlan || memcmp(dhcpd_host, address, 4))
		dhcpd_clear_all();
	dhcpd_vlan = vlan;
	memcpy(dhcpd_host, address, 4);
	dhcpd_state.enabled = DHCPD_READY;
	timer_restart(&dhcpd_second);
	return true;
}

void dhcpd_stop(void) __banked __reentrant
{
	if (dhcpd_state.conn) {
		uip_udp_remove(dhcpd_state.conn);
		dhcpd_state.conn = 0;
	}
	dhcpd_state.enabled = DHCPD_OFF;
	dhcpd_output_unicast = false;
}

void dhcpd_tick(void) __banked __reentrant
{
	static __xdata uint16_t i;
	static __xdata struct dhcpd_lease * __xdata lease;

	if (!timer_expired(&dhcpd_second))
		return;
	timer_reset(&dhcpd_second);
	for (i = 0; i < dhcpd_config.count; i++) {
		lease = &dhcpd_state.leases[i];
		if (lease->state == DHCPD_LEASE_FREE || !lease->remaining)
			continue;
		if (!--lease->remaining)
			memset(lease, 0, sizeof(struct dhcpd_lease));
	}
}

static bool dhcpd_slot_reserved(uint8_t slot) __reentrant
{
	static __xdata uint8_t host_octet;
	static __xdata uint8_t gateway_octet;
	static const __xdata uint8_t * __xdata gateway;

	host_octet = ((__xdata uint8_t *)dhcpd_host)[3];
	gateway = dhcpd_gateway(&dhcpd_config);
	gateway_octet = gateway[3];
	if ((uint16_t)dhcpd_config.first + slot == host_octet)
		return true;
	return !memcmp(gateway, dhcpd_host, 3)
	    && gateway_octet != host_octet
	    && dhcpd_address_valid(gateway)
	    && (uint16_t)dhcpd_config.first + slot == gateway_octet;
}

static void dhcpd_reply(int16_t slot, uint8_t type, bool unicast) __reentrant
{
	static __xdata uint8_t * __xdata p;
	static __xdata uint16_t pos;
	static __xdata uint32_t xid;
	static __xdata uint16_t flags;
	static __xdata uint16_t lease_time;
	static __xdata uint8_t mac[6];
	static const __xdata uint8_t * __xdata gateway;
	static const __xdata uint8_t * __xdata dns1;

	xid = DHCPD_P->xid;
	flags = DHCPD_P->flags;
	memcpy(mac, DHCPD_P->chaddr, 6);
	lease_time = dhcpd_lease_seconds();
	dhcpd_output_unicast = unicast && slot >= 0
			    && type == DHCP_ACK;
	memcpy(dhcpd_output_mac, mac, 6);
	if (dhcpd_output_unicast)
		dhcpd_lease_address(slot, dhcpd_output_ip);
	memset(DHCPD_P, 0, sizeof(struct dhcpd_pkt));
	DHCPD_P->op = DHCP_BOOTREPLY;
	DHCPD_P->htype = DHCP_HW_TYPE_ETH;
	DHCPD_P->hlen = 6;
	DHCPD_P->xid = xid;
	DHCPD_P->flags = flags;
	memcpy(DHCPD_P->chaddr, mac, 6);
	DHCPD_P->cookie[0] = 0x63;
	DHCPD_P->cookie[1] = 0x82;
	DHCPD_P->cookie[2] = 0x53;
	DHCPD_P->cookie[3] = 0x63;
	memcpy(DHCPD_P->siaddr, dhcpd_host, 4);
	if (slot >= 0)
		dhcpd_lease_address(slot, DHCPD_P->yiaddr);

	p = DHCPD_OPT;
	*p++ = DHCP_OPT_MSG_TYPE; *p++ = 1; *p++ = type;
	*p++ = DHCP_OPT_SERVER_ID; *p++ = 4;
	memcpy(p, dhcpd_host, 4); p += 4;
	pos = sizeof(struct dhcpd_pkt) + 9;
	if (type == DHCP_OFFER || type == DHCP_ACK) {
		*p++ = DHCP_OPT_LEASE; *p++ = 4;
		*p++ = 0;
		*p++ = 0;
		*p++ = lease_time >> 8;
		*p++ = lease_time; pos += 6;
		*p++ = DHCP_OPT_SUBNET; *p++ = 4;
		memcpy(p, uip_netmask, 4); p += 4; pos += 6;
		gateway = dhcpd_gateway(&dhcpd_config);
		if (dhcpd_address_valid(gateway)
		    && !memcmp(gateway, (__xdata uint8_t *)dhcpd_host, 3)
		    && !DHCPD_IP_EQUAL(gateway, (__xdata uint8_t *)dhcpd_host)) {
			*p++ = DHCP_OPT_ROUTER; *p++ = 4;
			memcpy(p, gateway, 4); p += 4; pos += 6;
		}
		dns1 = dhcpd_has_ip(dhcpd_config.dns[0])
		     ? dhcpd_config.dns[0] : dns_state.server[0];
		if (dhcpd_has_ip(dns1)) {
			*p++ = DHCP_OPT_DNS;
			*p++ = dhcpd_has_ip(dhcpd_config.dns[1]) ? 8 : 4;
			memcpy(p, dns1, 4); p += 4; pos += 6;
			if (dhcpd_has_ip(dhcpd_config.dns[1])) {
				memcpy(p, dhcpd_config.dns[1], 4);
				p += 4;
				pos += 4;
			}
		} else if (dhcpd_has_ip(dhcpd_config.dns[1])) {
			*p++ = DHCP_OPT_DNS; *p++ = 4;
			memcpy(p, dhcpd_config.dns[1], 4);
			p += 4;
			pos += 6;
		}
		if (dhcpd_option43_len) {
			*p++ = DHCP_OPT_VENDOR;
			*p++ = dhcpd_option43_len;
			memcpy(p, dhcpd_config.option43, dhcpd_option43_len);
			p += dhcpd_option43_len;
			pos += 2 + dhcpd_option43_len;
		}
	}
	*p++ = DHCP_OPT_END;
	pos++;
	while (pos < 300) {
		*p++ = 0;
		pos++;
	}
	uip_udp_send(pos);
}

void dhcpd_callback(uint16_t lport) __banked __reentrant
{
	static const __xdata uint8_t * __xdata requested;
	static const __xdata uint8_t * __xdata server_id;
	static __xdata uint16_t remaining;
	static __xdata uint16_t option_offset;
	static __xdata uint16_t last;
	static __xdata int16_t slot;
	static __xdata int16_t free_slot;
	static __xdata int16_t requested_slot;
	static __xdata uint8_t type;
	static __xdata uint8_t code;
	static __xdata uint8_t length;
	static __xdata uint8_t has_ciaddr;
	static __xdata uint8_t ended;
	static __xdata uint16_t i;

	dhcpd_output_unicast = false;
	if (!dhcpd_state.enabled || !dhcpd_state.conn
	    || lport != dhcpd_state.conn->lport || !uip_newdata()
	    || uip_len <= sizeof(struct dhcpd_pkt))
		return;
	if (DHCPD_P->op != DHCP_BOOTREQUEST || DHCPD_P->htype != DHCP_HW_TYPE_ETH
	    || DHCPD_P->hlen != 6
	    || DHCPD_P->cookie[0] != 0x63 || DHCPD_P->cookie[1] != 0x82
	    || DHCPD_P->cookie[2] != 0x53 || DHCPD_P->cookie[3] != 0x63
	    || DHCPD_P->giaddr[0] || DHCPD_P->giaddr[1]
	    || DHCPD_P->giaddr[2] || DHCPD_P->giaddr[3]
	    || (DHCPD_P->chaddr[0] & 1)
	    || !(DHCPD_P->chaddr[0] | DHCPD_P->chaddr[1] | DHCPD_P->chaddr[2]
		 | DHCPD_P->chaddr[3] | DHCPD_P->chaddr[4] | DHCPD_P->chaddr[5])) {
		uip_len = 0;
		return;
	}

	requested = 0;
	server_id = 0;
	type = 0;
	ended = 0;
	option_offset = 0;
	remaining = uip_len - sizeof(struct dhcpd_pkt);
	while (remaining) {
		code = DHCPD_OPT[option_offset++];
		remaining--;
		if (code == DHCP_OPT_END) {
			ended = 1;
			break;
		}
		if (code == DHCP_OPT_PAD)
			continue;
		if (!remaining) {
			uip_len = 0;
			return;
		}
		length = DHCPD_OPT[option_offset++];
		remaining--;
		if (length > remaining) {
			uip_len = 0;
			return;
		}
		if (code == DHCP_OPT_MSG_TYPE) {
			if (length != 1 || type) {
				uip_len = 0;
				return;
			}
			type = DHCPD_OPT[option_offset];
		} else if (code == DHCP_OPT_REQUEST_IP || code == DHCP_OPT_SERVER_ID) {
			if (length != 4) {
				uip_len = 0;
				return;
			}
			if (code == DHCP_OPT_REQUEST_IP)
				requested = DHCPD_OPT + option_offset;
			else
				server_id = DHCPD_OPT + option_offset;
		}
		option_offset += length;
		remaining -= length;
	}
	if (!ended || !type
	    || (server_id
		&& !DHCPD_IP_EQUAL(server_id, (__xdata uint8_t *)dhcpd_host))) {
		uip_len = 0;
		return;
	}

	slot = free_slot = -1;
	for (i = 0; i < dhcpd_config.count; i++) {
		if (dhcpd_slot_reserved(i))
			continue;
		if (dhcpd_state.leases[i].state == DHCPD_LEASE_FREE) {
			if (free_slot < 0)
				free_slot = i;
		} else if ((dhcpd_state.leases[i].state == DHCPD_LEASE_OFFERED
			    || dhcpd_state.leases[i].state == DHCPD_LEASE_BOUND)
			   && DHCPD_MAC_EQUAL(dhcpd_state.leases[i].mac, DHCPD_P->chaddr)) {
			slot = i;
			break;
		}
	}

	if (type == DHCP_DISCOVER) {
		if (slot < 0) {
			if (free_slot < 0) {
				uip_len = 0;
				return;
			}
			slot = free_slot;
			memset(&dhcpd_state.leases[slot], 0, sizeof(struct dhcpd_lease));
			memcpy(dhcpd_state.leases[slot].mac, DHCPD_P->chaddr, 6);
			dhcpd_state.leases[slot].remaining = DHCPD_OFFER_TIME;
			dhcpd_state.leases[slot].state = DHCPD_LEASE_OFFERED;
		}
		dhcpd_reply(slot, DHCP_OFFER, false);
		return;
	}

	has_ciaddr = DHCPD_P->ciaddr[0] | DHCPD_P->ciaddr[1]
		   | DHCPD_P->ciaddr[2] | DHCPD_P->ciaddr[3];
	if (has_ciaddr && (type == DHCP_REQUEST || type == DHCP_RELEASE))
		requested = DHCPD_P->ciaddr;
	if (!requested) {
		uip_len = 0;
		return;
	}
	last = (uint16_t)dhcpd_config.first + dhcpd_config.count - 1;
	requested_slot = -1;
	if (!memcmp(requested, dhcpd_host, 3)
	    && requested[3] >= dhcpd_config.first && requested[3] <= last)
		requested_slot = requested[3] - dhcpd_config.first;
	if (requested_slot < 0 || slot != requested_slot
	    || dhcpd_slot_reserved(requested_slot)) {
		if (type == DHCP_REQUEST && server_id)
			dhcpd_reply(-1, DHCP_NAK, false);
		else
			uip_len = 0;
		return;
	}

	switch (type) {
	case DHCP_REQUEST:
		dhcpd_state.leases[slot].remaining = dhcpd_lease_seconds();
		dhcpd_state.leases[slot].state = DHCPD_LEASE_BOUND;
		dhcpd_reply(slot, DHCP_ACK, has_ciaddr);
		break;
	case DHCP_RELEASE:
		if (dhcpd_state.leases[slot].state == DHCPD_LEASE_BOUND)
			memset(&dhcpd_state.leases[slot], 0, sizeof(struct dhcpd_lease));
		uip_len = 0;
		break;
	case DHCP_DECLINE:
		if (dhcpd_state.leases[slot].state != DHCPD_LEASE_OFFERED) {
			uip_len = 0;
			break;
		}
		dhcpd_state.leases[slot].state = DHCPD_LEASE_DECLINED;
		dhcpd_state.leases[slot].remaining = DHCPD_DECLINE_TIME;
		uip_len = 0;
		break;
	default:
		uip_len = 0;
		break;
	}
}

bool dhcpd_input(void) __banked __reentrant
{
#define DHCPD_IP ((__xdata struct uip_udpip_hdr *)(uip_buf + UIP_LLH_LEN))
	if (!dhcpd_state.conn || rx_packet_vlan != dhcpd_vlan
	    || uip_len < UIP_LLH_LEN)
		return false;
	if (uip_buf[UIP_LLH_LEN - 2] == 0x08
	    && uip_buf[UIP_LLH_LEN - 1] == 0x06
	    && dhcpd_vlan != management_vlan) {
		uip_ipaddr_copy(dhcpd_saved_host, uip_hostaddr);
		uip_ipaddr_copy(uip_hostaddr, dhcpd_host);
		uip_arp_service_input();
		uip_ipaddr_copy(uip_hostaddr, dhcpd_saved_host);
		if (uip_len)
			dhcpd_output();
		return true;
	}
	if (uip_buf[UIP_LLH_LEN - 2] != 0x08
	    || uip_buf[UIP_LLH_LEN - 1] != 0x00
	    || uip_len < UIP_LLH_LEN + UIP_IPUDPH_LEN
	    || DHCPD_IP->vhl != 0x45
	    || DHCPD_IP->proto != UIP_PROTO_UDP
	    || DHCPD_IP->srcport != HTONS(DHCPD_CLIENT_PORT)
	    || DHCPD_IP->destport != HTONS(DHCPD_SERVER_PORT))
		return false;

	uip_ipaddr_copy(dhcpd_saved_host, uip_hostaddr);
	uip_ipaddr_copy(uip_hostaddr, dhcpd_host);
	uip_input();
	uip_ipaddr_copy(uip_hostaddr, dhcpd_saved_host);
	if (uip_len) {
		uip_arp_dhcp_output();
		dhcpd_output();
	}
	return true;
#undef DHCPD_IP
}

void dhcpd_status(void) __banked __reentrant
{
	static __xdata uint8_t address[4], first[4], last[4];
	static __xdata uint16_t vlan;
	dhcpd_service_address(address);
	memcpy(first, address, 3); first[3] = dhcpd_config.first;
	memcpy(last, address, 3); last[3] = dhcpd_config.first
					 + dhcpd_config.count - 1;
	vlan = dhcpd_config_vlan();
	if (!vlan)
		vlan = management_vlan;
	print_string("DHCPD ");
	print_string(dhcpd_state.enabled ? "on" : "off");
	print_string(", service ");
	dhcpd_print_ip(address);
	print_string(", VLAN ");
	itoa_short(vlan);
	print_string(", pool ");
	dhcpd_print_ip(first);
	write_char('-');
	dhcpd_print_ip(last);
	print_string(", leases ");
	itoa(dhcpd_lease_count());
	write_char('/');
	itoa(DHCPD_MAX_LEASES);
	write_char('\n');
}

void dhcpd_leases_show(void) __banked __reentrant
{
	static __xdata uint16_t i;
	static __xdata uint8_t address[4];
	static __xdata struct dhcpd_lease * __xdata lease;

	for (i = 0; i < dhcpd_config.count; i++) {
		lease = &dhcpd_state.leases[i];
		if (lease->state == DHCPD_LEASE_FREE)
			continue;
		dhcpd_lease_address(i, address);
		dhcpd_print_mac(lease->mac);
		write_char(' ');
		dhcpd_print_ip(address);
		if (lease->state == DHCPD_LEASE_BOUND)
			print_string(" bound ");
		else if (lease->state == DHCPD_LEASE_DECLINED)
			print_string(" declined ");
		else
			print_string(" offered ");
		print_short(lease->remaining);
		write_char('\n');
	}
}
