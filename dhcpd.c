#pragma codeseg BANK3
#pragma constseg BANK3

#include <stdint.h>
#include "rtl837x_common.h"
#include "rtl837x_sfr.h"
#include "dhcp.h"
#include "dhcpd.h"
#include "timer.h"
#include "uip.h"

#define DHCP_HW_TYPE_ETH	1
#define DHCP_BOOTREQUEST	1
#define DHCP_BOOTREPLY		2
#define DHCP_COOKIE_LEN		4

#define DHCP_OPT_SUBNET		1
#define DHCP_OPT_ROUTER		3
#define DHCP_OPT_DNS		6
#define DHCP_OPT_REQUEST_IP	50
#define DHCP_OPT_LEASE		51
#define DHCP_OPT_MSG_TYPE	53
#define DHCP_OPT_SERVER_ID	54
#define DHCP_OPT_RENEWAL	58
#define DHCP_OPT_REBIND		59
#define DHCP_OPT_END		255
#define DHCP_OPT_PAD		0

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
#define DHCPD_OPT ((__xdata uint8_t *)(uip_appdata) + sizeof(struct dhcpd_pkt))

__xdata struct dhcpd_state_t dhcpd_state;
__xdata bool dhcpd_output_unicast;
__xdata uint8_t dhcpd_output_mac[6];
__xdata uint8_t dhcpd_output_ip[4];
extern __xdata struct dhcp_state dhcp_state;
extern __xdata uip_ipaddr_t uip_hostaddr, uip_draddr, uip_netmask;
static __xdata struct timer dhcpd_second;
static __xdata uip_ipaddr_t dhcpd_broadcast;
static __xdata int8_t dhcpd_find_index;
static __xdata uint16_t dhcpd_option_left;
static __xdata uint16_t dhcpd_option_offset;
static __xdata uint8_t dhcpd_option_code;
static __xdata uint8_t dhcpd_option_length;
static __xdata uint8_t * __xdata dhcpd_option_ptr;

#define DHCPD_IP_EQUAL(a,b) ((a)[0] == (b)[0] && (a)[1] == (b)[1] && \
			      (a)[2] == (b)[2] && (a)[3] == (b)[3])
#define DHCPD_IP_ZERO(ip) (!((ip)[0] | (ip)[1] | (ip)[2] | (ip)[3]))
#define DHCPD_MAC_EQUAL(a,b) ((a)[0] == (b)[0] && (a)[1] == (b)[1] && \
			       (a)[2] == (b)[2] && (a)[3] == (b)[3] && \
			       (a)[4] == (b)[4] && (a)[5] == (b)[5])

static bool netmask_valid(__xdata uint8_t *mask) __reentrant
{
	static __xdata bool zero_seen;
	static __xdata uint8_t i;
	static __xdata uint8_t bit;
	zero_seen = false;
	for (i = 0; i < 4; i++) {
		for (bit = 0x80; bit; bit >>= 1) {
			static __xdata bool set;
			set = (mask[i] & bit) != 0;
			if (zero_seen && set)
				return false;
			zero_seen |= !set;
		}
	}
	return !DHCPD_IP_ZERO(mask);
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

#define DHCPD_SAME_SUBNET(a,b,m) (((a)[0] & (m)[0]) == ((b)[0] & (m)[0]) && \
				  ((a)[1] & (m)[1]) == ((b)[1] & (m)[1]) && \
				  ((a)[2] & (m)[2]) == ((b)[2] & (m)[2]) && \
				  ((a)[3] & (m)[3]) == ((b)[3] & (m)[3]))
#define DHCPD_IP_LE(a,b) ((a)[0] < (b)[0] || ((a)[0] == (b)[0] && \
			  ((a)[1] < (b)[1] || ((a)[1] == (b)[1] && \
			  ((a)[2] < (b)[2] || ((a)[2] == (b)[2] && \
			  ((a)[3] <= (b)[3])))))))

static bool pool_has_host(void) __reentrant
{
	static __xdata uint8_t host[4];
	memcpy(host, uip_hostaddr, 4);
	return DHCPD_IP_LE(dhcpd_state.pool_start, host)
	    && DHCPD_IP_LE(host, dhcpd_state.pool_end);
}

static bool pool_has_reserved_address(void) __reentrant
{
	static __xdata uint8_t host[4], network[4], broadcast[4];
	static __xdata uint8_t i;
	memcpy(host, uip_hostaddr, 4);
	for (i = 0; i < 4; i++) {
		network[i] = host[i] & dhcpd_state.netmask[i];
		broadcast[i] = network[i] | ~dhcpd_state.netmask[i];
	}
	return (DHCPD_IP_LE(dhcpd_state.pool_start, network)
		&& DHCPD_IP_LE(network, dhcpd_state.pool_end))
	    || (DHCPD_IP_LE(dhcpd_state.pool_start, broadcast)
		&& DHCPD_IP_LE(broadcast, dhcpd_state.pool_end));
}

static uint8_t pool_size(void) __reentrant
{
	static __xdata uint8_t ip[4];
	static __xdata uint8_t n;
	static __xdata bool ok;

	n = 0;
	memcpy(ip, dhcpd_state.pool_start, 4);
	while (n < DHCPD_MAX_LEASES + 1) {
		n++;
		if (DHCPD_IP_EQUAL(ip, dhcpd_state.pool_end))
			break;
		ok = 1;
		ip[3]++;
		if (!ip[3]) {
			ip[2]++;
			if (!ip[2]) {
				ip[1]++;
				if (!ip[1]) {
					ip[0]++;
					if (!ip[0]) ok = 0;
				}
			}
		}
		if (!ok)
			break;
	}
	return n;
}

bool dhcpd_valid_config(void) __banked __reentrant
{
	static __xdata uint8_t host[4];

	memcpy(host, uip_hostaddr, 4);
	if (dhcpd_state.lease_time < 60 || !netmask_valid(dhcpd_state.netmask))
		return false;
	if (!DHCPD_IP_LE(dhcpd_state.pool_start, dhcpd_state.pool_end))
		return false;
	if (pool_size() > DHCPD_MAX_LEASES || pool_has_host() || pool_has_reserved_address()
	    || (DHCPD_IP_LE(dhcpd_state.pool_start, dhcpd_state.gateway)
		&& DHCPD_IP_LE(dhcpd_state.gateway, dhcpd_state.pool_end)))
		return false;
	return DHCPD_SAME_SUBNET(dhcpd_state.pool_start, host, dhcpd_state.netmask)
	    && DHCPD_SAME_SUBNET(dhcpd_state.pool_end, host, dhcpd_state.netmask)
	    && DHCPD_SAME_SUBNET(dhcpd_state.gateway, host, dhcpd_state.netmask);
}

void dhcpd_clear_all(void) __banked __reentrant
{
	memset(dhcpd_state.leases, 0, sizeof(dhcpd_state.leases));
}

bool dhcpd_clear_mac(__xdata uint8_t *mac) __banked __reentrant
{
	static __xdata uint8_t i;
	for (i = 0; i < DHCPD_MAX_LEASES; i++) {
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
	static __xdata uint8_t n;
	static __xdata uint8_t i;
	n = 0;
	for (i = 0; i < DHCPD_MAX_LEASES; i++)
		if (dhcpd_state.leases[i].state != DHCPD_LEASE_FREE)
			n++;
	return n;
}

bool dhcpd_pool_set(__xdata uint8_t *start, __xdata uint8_t *end) __banked __reentrant
{
	static __xdata uint8_t host[4];
	static __xdata uint8_t old_start[4], old_end[4];
	static __xdata bool valid;

	memcpy(old_start, dhcpd_state.pool_start, 4);
	memcpy(old_end, dhcpd_state.pool_end, 4);
	memcpy(dhcpd_state.pool_start, start, 4);
	memcpy(dhcpd_state.pool_end, end, 4);
	memcpy(host, uip_hostaddr, 4);
	valid = DHCPD_IP_LE(start, end) && pool_size() <= DHCPD_MAX_LEASES
	     && !(DHCPD_IP_LE(start, host) && DHCPD_IP_LE(host, end))
	     && (!dhcpd_state.enabled
		 || !(DHCPD_IP_LE(start, dhcpd_state.gateway)
		      && DHCPD_IP_LE(dhcpd_state.gateway, end)))
	     && DHCPD_SAME_SUBNET(start, host, dhcpd_state.netmask)
	     && DHCPD_SAME_SUBNET(end, host, dhcpd_state.netmask)
	     && !pool_has_reserved_address();
	if (!valid) {
		memcpy(dhcpd_state.pool_start, old_start, 4);
		memcpy(dhcpd_state.pool_end, old_end, 4);
		return false;
	}
	if (!DHCPD_IP_EQUAL(old_start, start) || !DHCPD_IP_EQUAL(old_end, end))
		dhcpd_clear_all();
	dhcpd_state.configured = 1;
	return true;
}

bool dhcpd_netmask_set(__xdata uint8_t *ip) __banked __reentrant
{
	if (!netmask_valid(ip))
		return false;
	if (DHCPD_IP_EQUAL(dhcpd_state.netmask, ip))
		return true;
	dhcpd_stop();
	memcpy(dhcpd_state.netmask, ip, 4);
	dhcpd_state.configured = 1;
	return true;
}

bool dhcpd_gateway_set(__xdata uint8_t *ip) __banked __reentrant
{
	static __xdata uint8_t host[4], network[4], broadcast[4];
	static __xdata uint8_t i;
	memcpy(host, uip_hostaddr, 4);
	for (i = 0; i < 4; i++) {
		network[i] = host[i] & dhcpd_state.netmask[i];
		broadcast[i] = network[i] | ~dhcpd_state.netmask[i];
	}
	if (!DHCPD_SAME_SUBNET(ip, host, dhcpd_state.netmask)
	    || DHCPD_IP_EQUAL(ip, host) || DHCPD_IP_EQUAL(ip, network) || DHCPD_IP_EQUAL(ip, broadcast)
	    || (dhcpd_state.enabled
		&& DHCPD_IP_LE(dhcpd_state.pool_start, ip)
		&& DHCPD_IP_LE(ip, dhcpd_state.pool_end)))
		return false;
	if (DHCPD_IP_EQUAL(dhcpd_state.gateway, ip))
		return true;
	dhcpd_stop();
	memcpy(dhcpd_state.gateway, ip, 4);
	dhcpd_state.configured = 1;
	return true;
}

bool dhcpd_dns_set(__xdata uint8_t *primary, __xdata uint8_t *secondary) __banked __reentrant
{
	memcpy(dhcpd_state.dns1, primary, 4);
	memcpy(dhcpd_state.dns2, secondary, 4);
	dhcpd_state.configured = 1;
	return true;
}

bool dhcpd_lease_set(uint32_t seconds) __banked __reentrant
{
	if (seconds < 60)
		return false;
	dhcpd_state.lease_time = seconds;
	dhcpd_state.configured = 1;
	return true;
}

void dhcpd_init(void) __banked __reentrant
{
	static __xdata uint8_t * __xdata host = (__xdata uint8_t *)uip_hostaddr;
	static __xdata uint8_t * __xdata mask = (__xdata uint8_t *)uip_netmask;
	static __xdata uint8_t * __xdata gw = (__xdata uint8_t *)uip_draddr;

	memset(&dhcpd_state, 0, sizeof(dhcpd_state));
	dhcpd_state.lease_time = DHCPD_DEFAULT_LEASE;
	memcpy(dhcpd_state.netmask, mask, 4);
	memcpy(dhcpd_state.gateway, gw, 4);
	memcpy(dhcpd_state.pool_start, host, 4);
	memcpy(dhcpd_state.pool_end, host, 4);
	dhcpd_state.pool_start[3] = 100;
	dhcpd_state.pool_end[3] = 115;
	dhcpd_output_unicast = false;
	memset(dhcpd_output_mac, 0, sizeof(dhcpd_output_mac));
	memset(dhcpd_output_ip, 0, sizeof(dhcpd_output_ip));
	timer_set(&dhcpd_second, SYS_TICK_HZ);
}

void dhcpd_sync_defaults(void) __banked __reentrant
{
	if (dhcpd_state.configured)
		return;
	memcpy(dhcpd_state.netmask, uip_netmask, 4);
	memcpy(dhcpd_state.gateway, uip_draddr, 4);
	memcpy(dhcpd_state.pool_start, uip_hostaddr, 4);
	memcpy(dhcpd_state.pool_end, uip_hostaddr, 4);
	dhcpd_state.pool_start[3] = 100;
	dhcpd_state.pool_end[3] = 115;
	if (((__xdata uint8_t *)uip_hostaddr)[3] >= 100
	    && ((__xdata uint8_t *)uip_hostaddr)[3] <= 115) {
		dhcpd_state.pool_start[3] = 200;
		dhcpd_state.pool_end[3] = 215;
	}
}

bool dhcpd_start(void) __banked __reentrant
{
	dhcpd_sync_defaults();
	if (dhcpd_state.enabled && dhcpd_valid_config())
		return true;
	if (dhcpd_state.enabled)
		dhcpd_stop();
	if (!dhcpd_valid_config())
		return false;
	if (dhcp_state.state != DHCP_OFF)
		dhcp_stop();
	uip_ipaddr(dhcpd_broadcast, 255, 255, 255, 255);
	dhcpd_state.conn = uip_udp_new(&dhcpd_broadcast, HTONS(DHCPD_CLIENT_PORT));
	if (!dhcpd_state.conn)
		return false;
	uip_udp_bind(dhcpd_state.conn, HTONS(DHCPD_SERVER_PORT));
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
	dhcpd_clear_all();
}

void dhcpd_tick(void) __banked __reentrant
{
	static __xdata uint8_t i;
	if (!dhcpd_state.enabled || !timer_expired(&dhcpd_second))
		return;
	timer_reset(&dhcpd_second);
	for (i = 0; i < DHCPD_MAX_LEASES; i++) {
		static __xdata struct dhcpd_lease * __xdata lease;
		lease = &dhcpd_state.leases[i];
		if (lease->state == DHCPD_LEASE_FREE || !lease->remaining)
			continue;
		if (!--lease->remaining)
			memset(lease, 0, sizeof(struct dhcpd_lease));
	}
}

static int8_t dhcpd_find_mac(__xdata uint8_t *mac) __reentrant
{
	for (dhcpd_find_index = 0; dhcpd_find_index < DHCPD_MAX_LEASES; dhcpd_find_index++)
		if ((dhcpd_state.leases[dhcpd_find_index].state == DHCPD_LEASE_OFFERED
		     || dhcpd_state.leases[dhcpd_find_index].state == DHCPD_LEASE_BOUND)
		    && DHCPD_MAC_EQUAL(dhcpd_state.leases[dhcpd_find_index].mac, mac))
			return dhcpd_find_index;
	return -1;
}

static int8_t dhcpd_find_ip(__xdata uint8_t *ip) __reentrant
{
	for (dhcpd_find_index = 0; dhcpd_find_index < DHCPD_MAX_LEASES; dhcpd_find_index++)
		if (dhcpd_state.leases[dhcpd_find_index].state != DHCPD_LEASE_FREE
		    && DHCPD_IP_EQUAL(dhcpd_state.leases[dhcpd_find_index].ip, ip))
			return dhcpd_find_index;
	return -1;
}

static int8_t dhcpd_allocate(__xdata uint8_t *mac, uint32_t xid) __reentrant
{
	static __xdata int8_t existing;
	static __xdata uint8_t ip[4];
	static __xdata bool ok;
	static __xdata int8_t i;

	existing = dhcpd_find_mac(mac);
	if (existing >= 0)
		return existing;
	memcpy(ip, dhcpd_state.pool_start, 4);
	while (DHCPD_IP_LE(ip, dhcpd_state.pool_end)) {
		if (dhcpd_find_ip(ip) < 0) {
			for (i = 0; i < DHCPD_MAX_LEASES; i++) {
				static __xdata struct dhcpd_lease * __xdata lease;
				lease = &dhcpd_state.leases[i];
				if (lease->state != DHCPD_LEASE_FREE)
					continue;
				memset(lease, 0, sizeof(struct dhcpd_lease));
				memcpy(lease->mac, mac, 6);
				memcpy(lease->ip, ip, 4);
				lease->xid = xid;
				lease->remaining = DHCPD_OFFER_TIME;
				lease->state = DHCPD_LEASE_OFFERED;
				return i;
			}
		}
		ok = 1;
		ip[3]++;
		if (!ip[3]) {
			ip[2]++;
			if (!ip[2]) {
				ip[1]++;
				if (!ip[1]) {
					ip[0]++;
					if (!ip[0]) ok = 0;
				}
			}
		}
		if (!ok)
			break;
	}
	return -1;
}

static uint16_t dhcpd_find_option(uint8_t want, __xdata uint8_t *length) __reentrant
{
	dhcpd_option_left = 0;
	dhcpd_option_offset = sizeof(struct dhcpd_pkt);
	if (uip_len >= sizeof(struct dhcpd_pkt))
		dhcpd_option_left = uip_len - sizeof(struct dhcpd_pkt);
	dhcpd_option_ptr = DHCPD_OPT;
	while (dhcpd_option_left) {
		dhcpd_option_code = *dhcpd_option_ptr++;
		dhcpd_option_offset++;
		dhcpd_option_left--;
		if (dhcpd_option_code == DHCP_OPT_PAD)
			continue;
		if (dhcpd_option_code == DHCP_OPT_END)
			return 0;
		if (!dhcpd_option_left)
			return 0;
		dhcpd_option_length = *dhcpd_option_ptr++;
		dhcpd_option_offset++;
		dhcpd_option_left--;
		if (dhcpd_option_length > dhcpd_option_left)
			return 0;
		if (dhcpd_option_code == want) {
			*length = dhcpd_option_length;
			return dhcpd_option_offset;
		}
		dhcpd_option_ptr += dhcpd_option_length;
		dhcpd_option_offset += dhcpd_option_length;
		dhcpd_option_left -= dhcpd_option_length;
	}
	return 0;
}

static void dhcpd_reply(int8_t index, uint8_t type) __reentrant
{
	static __xdata struct dhcpd_lease * __xdata lease;
	static __xdata uint8_t * __xdata p;
	static __xdata uint16_t pos;
	static __xdata uint32_t xid;
	static __xdata uint16_t flags;
	static __xdata uint8_t mac[6];

	xid = DHCPD_P->xid;
	flags = DHCPD_P->flags;
	memcpy(mac, DHCPD_P->chaddr, 6);
	memcpy(dhcpd_output_mac, mac, 6);
	lease = 0;
	if (index >= 0)
		lease = &dhcpd_state.leases[index];
	dhcpd_output_unicast = lease && (type == DHCP_OFFER || type == DHCP_ACK)
			    && !(flags & HTONS(0x8000));
	if (dhcpd_output_unicast)
		memcpy(dhcpd_output_ip, lease->ip, 4);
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
	memcpy(DHCPD_P->siaddr, uip_hostaddr, 4);
	if (lease)
		memcpy(DHCPD_P->yiaddr, lease->ip, 4);

	p = DHCPD_OPT;
	*p++ = DHCP_OPT_MSG_TYPE; *p++ = 1; *p++ = type;
	pos = sizeof(struct dhcpd_pkt);
	pos += 3;
	p = (__xdata uint8_t *)uip_appdata + pos;
	*p++ = DHCP_OPT_SERVER_ID; *p++ = 4;
	memcpy(p, uip_hostaddr, 4); p += 4; pos += 6;
	if (type == DHCP_OFFER || type == DHCP_ACK) {
		p = (__xdata uint8_t *)uip_appdata + pos;
		*p++ = DHCP_OPT_LEASE; *p++ = 4;
		*p++ = dhcpd_state.lease_time >> 24;
		*p++ = dhcpd_state.lease_time >> 16;
		*p++ = dhcpd_state.lease_time >> 8;
		*p++ = dhcpd_state.lease_time; pos += 6;
		*p++ = DHCP_OPT_SUBNET; *p++ = 4;
		memcpy(p, dhcpd_state.netmask, 4); p += 4; pos += 6;
		*p++ = DHCP_OPT_ROUTER; *p++ = 4;
		memcpy(p, dhcpd_state.gateway, 4); p += 4; pos += 6;
		p = (__xdata uint8_t *)uip_appdata + pos;
		if (!DHCPD_IP_ZERO(dhcpd_state.dns1) || !DHCPD_IP_ZERO(dhcpd_state.dns2)) {
			*p++ = DHCP_OPT_DNS;
			pos++;
			if (!DHCPD_IP_ZERO(dhcpd_state.dns1) && !DHCPD_IP_ZERO(dhcpd_state.dns2))
				*p++ = 8;
			else
				*p++ = 4;
			pos++;
			if (!DHCPD_IP_ZERO(dhcpd_state.dns1)) {
				memcpy(p, dhcpd_state.dns1, 4);
				p += 4;
				pos += 4;
			}
			if (!DHCPD_IP_ZERO(dhcpd_state.dns2)) {
				memcpy(p, dhcpd_state.dns2, 4);
				p += 4;
				pos += 4;
			}
		}
		*p++ = DHCP_OPT_RENEWAL; *p++ = 4;
		*p++ = dhcpd_state.lease_time >> 25;
		*p++ = dhcpd_state.lease_time >> 17;
		*p++ = dhcpd_state.lease_time >> 9;
		*p++ = dhcpd_state.lease_time >> 1; pos += 6;
		*p++ = DHCP_OPT_REBIND; *p++ = 4;
		*p++ = (dhcpd_state.lease_time * 7) >> 27;
		*p++ = (dhcpd_state.lease_time * 7) >> 19;
		*p++ = (dhcpd_state.lease_time * 7) >> 11;
		*p++ = (dhcpd_state.lease_time * 7) >> 3; pos += 6;
	}
	*p++ = DHCP_OPT_END;
	pos++;
	while (pos < 300) {
		*p++ = 0;
		pos++;
	}
	uip_udp_send(pos);
}

static void dhcpd_release(void) __reentrant
{
	static __xdata uint8_t mac[6];
	static __xdata uint8_t * __xdata server_id;
	static __xdata uint16_t offset;
	static __xdata uint8_t server_id_length;
	static __xdata int8_t index;

	server_id_length = 0;
	offset = dhcpd_find_option(DHCP_OPT_SERVER_ID, &server_id_length);
	server_id = 0;
	if (offset)
		server_id = (__xdata uint8_t *)uip_appdata + offset;
	if (!offset || server_id_length != 4
	    || !DHCPD_IP_EQUAL(server_id, (__xdata uint8_t *)uip_hostaddr))
		return;

	memcpy(mac, DHCPD_P->chaddr, 6);
	index = dhcpd_find_mac(mac);
	if (index < 0 || dhcpd_state.leases[index].state != DHCPD_LEASE_BOUND
	    || !DHCPD_IP_EQUAL(DHCPD_P->ciaddr, dhcpd_state.leases[index].ip))
		return;
	dhcpd_clear_mac(mac);
}

static void dhcpd_decline(void) __reentrant
{
	static __xdata uint8_t * __xdata value;
	static __xdata uint16_t offset;
	static __xdata uint8_t length;
	static __xdata int8_t index;
	static __xdata uint8_t * __xdata server_id;
	static __xdata uint8_t server_id_length;

	server_id_length = 0;
	offset = dhcpd_find_option(DHCP_OPT_SERVER_ID, &server_id_length);
	server_id = 0;
	if (offset)
		server_id = (__xdata uint8_t *)uip_appdata + offset;
	if (!offset || server_id_length != 4
	    || !DHCPD_IP_EQUAL(server_id, (__xdata uint8_t *)uip_hostaddr))
		return;
	index = dhcpd_find_mac(DHCPD_P->chaddr);
	length = 0;
	offset = dhcpd_find_option(DHCP_OPT_REQUEST_IP, &length);
	value = 0;
	if (offset)
		value = (__xdata uint8_t *)uip_appdata + offset;
	if (index < 0 || !offset || length != 4
	    || dhcpd_state.leases[index].state != DHCPD_LEASE_OFFERED
	    || !DHCPD_IP_EQUAL(value, dhcpd_state.leases[index].ip))
		return;
	dhcpd_state.leases[index].state = DHCPD_LEASE_DECLINED;
	dhcpd_state.leases[index].remaining = DHCPD_DECLINE_TIME;
}

void dhcpd_callback(uint16_t lport) __banked __reentrant
{
	static __xdata uint8_t * __xdata value;
	static __xdata uint8_t value_len;
	static __xdata uint16_t offset;
	static __xdata int8_t index;
	static __xdata uint8_t message;

	value_len = 0;
	if (!dhcpd_state.enabled || !dhcpd_state.conn
	    || lport != dhcpd_state.conn->lport || !uip_newdata())
		return;
	if (uip_len < sizeof(struct dhcpd_pkt)
	    || DHCPD_P->op != DHCP_BOOTREQUEST || DHCPD_P->htype != DHCP_HW_TYPE_ETH
	    || DHCPD_P->hlen != 6 || DHCPD_P->giaddr[0] || DHCPD_P->giaddr[1]
	    || DHCPD_P->giaddr[2] || DHCPD_P->giaddr[3]
	    || DHCPD_P->cookie[0] != 0x63 || DHCPD_P->cookie[1] != 0x82
	    || DHCPD_P->cookie[2] != 0x53 || DHCPD_P->cookie[3] != 0x63
	    || !(offset = dhcpd_find_option(DHCP_OPT_MSG_TYPE, &value_len))
	    || value_len != 1) {
		uip_len = 0;
		return;
	}
	value = (__xdata uint8_t *)uip_appdata + offset;
	message = *value;
	switch (message) {
	case DHCP_DISCOVER:
		index = dhcpd_allocate(DHCPD_P->chaddr, DHCPD_P->xid);
		if (index >= 0)
			dhcpd_reply(index, DHCP_OFFER);
		else
			uip_len = 0;
		break;
	case DHCP_REQUEST:
		index = dhcpd_find_mac(DHCPD_P->chaddr);
		value_len = 0;
		{
			static __xdata uint16_t request_offset;
			request_offset = dhcpd_find_option(DHCP_OPT_REQUEST_IP, &value_len);
			value = 0;
			if (request_offset)
				value = (__xdata uint8_t *)uip_appdata + request_offset;
			if (request_offset && value_len != 4) {
				uip_len = 0;
				break;
			}
		}
		{
			static __xdata uint8_t * __xdata server_id;
			static __xdata uint8_t server_id_len;
			server_id_len = 0;
			offset = dhcpd_find_option(DHCP_OPT_SERVER_ID, &server_id_len);
			server_id = 0;
			if (offset)
				server_id = (__xdata uint8_t *)uip_appdata + offset;
			if (offset
			    && (server_id_len != 4
				|| !DHCPD_IP_EQUAL(server_id, (__xdata uint8_t *)uip_hostaddr))) {
				uip_len = 0;
				break;
			}
		}
		if (!value)
			value = DHCPD_P->ciaddr;
		if (index < 0 || !DHCPD_IP_EQUAL(value, dhcpd_state.leases[index].ip)) {
			dhcpd_reply(-1, DHCP_NAK);
		} else {
			dhcpd_state.leases[index].xid = DHCPD_P->xid;
			dhcpd_state.leases[index].remaining = dhcpd_state.lease_time;
			dhcpd_state.leases[index].state = DHCPD_LEASE_BOUND;
			dhcpd_reply(index, DHCP_ACK);
		}
		break;
	case DHCP_RELEASE:
		dhcpd_release();
		uip_len = 0;
		break;
	case DHCP_DECLINE:
		dhcpd_decline();
		uip_len = 0;
		break;
	default:
		uip_len = 0;
		break;
	}
}

void dhcpd_status(void) __banked __reentrant
{
	print_string("DHCPD ");
	if (dhcpd_state.enabled)
		print_string("on");
	else
		print_string("off");
	print_string(", leases ");
	itoa(dhcpd_lease_count());
	write_char('/');
	itoa(DHCPD_MAX_LEASES);
	write_char('\n');
}

void dhcpd_leases_show(void) __banked __reentrant
{
	static __xdata uint8_t i;
	for (i = 0; i < DHCPD_MAX_LEASES; i++) {
		static __xdata struct dhcpd_lease * __xdata lease;
		lease = &dhcpd_state.leases[i];
		if (lease->state == DHCPD_LEASE_FREE)
			continue;
		dhcpd_print_mac(lease->mac);
		write_char(' ');
		dhcpd_print_ip(lease->ip);
		if (lease->state == DHCPD_LEASE_BOUND)
			print_string(" bound ");
		else if (lease->state == DHCPD_LEASE_DECLINED)
			print_string(" declined ");
		else
			print_string(" offered ");
		print_long(lease->remaining);
		write_char('\n');
	}
}
