#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include "rtl837x_common.h"
#include "dhcp.h"
#include "dhcpd.h"
#include "timer.h"
#include "uip.h"

#define CHECK(c, m) do { if (!(c)) { printf("FAIL: %s\n", (m)); return 1; } } while (0)

struct packet {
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

uint8_t buf[512];
uint16_t uip_len;
uint8_t uip_flags;
void *uip_appdata = buf;
volatile uint32_t ticks;
uip_ipaddr_t uip_hostaddr, uip_draddr, uip_netmask;
struct dhcp_state dhcp_state;
static struct uip_udp_conn conn;
static uint16_t send_len;
static int stop_client_calls;
static uint16_t request_flags;
static uint8_t release_server_id_valid;
static uint8_t release_ciaddr_valid;

void timer_set(struct timer *t, clock_time_t interval);

struct uip_udp_conn *uip_udp_new(uip_ipaddr_t *addr, uint16_t port)
{
	(void)addr;
	conn.rport = port;
	return &conn;
}
void uip_send(const void *data, uint16_t len) { (void)data; send_len = len; }
void dhcp_stop(void) { dhcp_state.state = DHCP_OFF; stop_client_calls++; }
void print_string(const char *s) { (void)s; }
void write_char(char c) { (void)c; }
void print_byte(uint8_t value) { (void)value; }
void print_long(uint32_t v) { (void)v; }
void itoa(uint8_t v) { (void)v; }

static void reset(void)
{
	uint8_t host[4] = { 192, 168, 2, 2 };
	uint8_t mask[4] = { 255, 255, 255, 0 };
	uint8_t gw[4] = { 192, 168, 2, 1 };
	memset(&dhcpd_state, 0xa5, sizeof(dhcpd_state));
	memcpy((uint8_t *)uip_hostaddr, host, 4);
	memcpy((uint8_t *)uip_netmask, mask, 4);
	memcpy((uint8_t *)uip_draddr, gw, 4);
	memset(buf, 0, sizeof(buf));
	memset(&conn, 0, sizeof(conn));
	ticks = 0;
	send_len = 0;
	stop_client_calls = 0;
	dhcp_state.state = DHCP_OFF;
	request_flags = 0;
	release_server_id_valid = 1;
	release_ciaddr_valid = 1;
	dhcpd_init();
}

static uint16_t request(uint8_t type, const uint8_t mac[6], const uint8_t requested[4])
{
	struct packet *p = (struct packet *)buf;
	uint8_t *o = buf + sizeof(*p);

	memset(buf, 0, sizeof(buf));
	p->op = 1;
	p->htype = 1;
	p->hlen = 6;
	p->xid = 0x12345678;
	p->flags = HTONS(request_flags);
	memcpy(p->chaddr, mac, 6);
	if ((type == 3 || type == 7) && !requested && dhcpd_lease_count()
	    && (type != 7 || release_ciaddr_valid)) {
		memcpy(p->ciaddr, dhcpd_state.leases[0].ip, 4);
	}
	p->cookie[0] = 0x63; p->cookie[1] = 0x82;
	p->cookie[2] = 0x53; p->cookie[3] = 0x63;
	*o++ = 53; *o++ = 1; *o++ = type;
	if (type == 4 || type == 7) {
		*o++ = 54; *o++ = 4;
		memcpy(o, (uint8_t *)uip_hostaddr, 4);
		if (type == 7 && !release_server_id_valid)
			o[3] ^= 1;
		o += 4;
	}
	if (requested) {
		*o++ = 50; *o++ = 4;
		memcpy(o, requested, 4);
		o += 4;
	}
	*o++ = 255;
	uip_len = o - buf;
	uip_flags = UIP_NEWDATA;
	uip_appdata = buf;
	send_len = 0;
	dhcpd_callback(HTONS(DHCPD_SERVER_PORT));
	return send_len;
}

int main(void)
{
	static const uint8_t mac[6] = { 0x02, 0x00, 0x00, 0x00, 0x00, 0x01 };
	static const uint8_t mac2[6] = { 0x02, 0x00, 0x00, 0x00, 0x00, 0x02 };
	static const uint8_t mac3[6] = { 0x02, 0x00, 0x00, 0x00, 0x00, 0x03 };
	uint8_t start[4] = { 192, 168, 2, 100 };
	uint8_t end[4] = { 192, 168, 2, 101 };
	uint8_t offered[4] = { 192, 168, 2, 100 };
	uint8_t wrong[4] = { 192, 168, 2, 99 };
	struct packet *p = (struct packet *)buf;
	uint8_t *o = buf + sizeof(*p);

	dhcpd_output_unicast = true;
	reset();
	CHECK(!dhcpd_output_unicast,
	      "DHCPD initialization clears stale unicast output state");
	CHECK(!dhcpd_state.conn && !dhcpd_lease_count(),
	      "DHCPD initialization clears the complete state object");
	{
		uint8_t invalid_mask[4] = { 255, 0, 255, 0 };
		CHECK(!dhcpd_netmask_set(invalid_mask),
		      "a non-contiguous DHCPD netmask is rejected directly");
		memcpy((uint8_t *)uip_netmask, invalid_mask, 4);
		dhcpd_sync_defaults();
		CHECK(!dhcpd_valid_config(),
		      "an invalid management netmask is rejected as a DHCPD default");
	}
	reset();
	{
		uint8_t mask16[4] = { 255, 255, 0, 0 };
		uint8_t gateway[4] = { 192, 168, 1, 1 };
		uint8_t gw_start[4] = { 192, 168, 1, 1 };
		uint8_t gw_end[4] = { 192, 168, 1, 2 };
		CHECK(dhcpd_netmask_set(mask16) && dhcpd_gateway_set(gateway)
		      && dhcpd_pool_set(gw_start, gw_end)
		      && !dhcpd_valid_config(),
		      "an intermediate pool may contain the gateway but cannot start");
	}
	reset();
	{
		uint8_t configured_host[4] = { 192, 168, 10, 247 };
		uint8_t configured_gw[4] = { 192, 168, 10, 1 };
		uint8_t mask[4] = { 255, 255, 255, 0 };
		memcpy((uint8_t *)uip_hostaddr, configured_host, 4);
		memcpy((uint8_t *)uip_draddr, configured_gw, 4);
		memcpy((uint8_t *)uip_netmask, mask, 4);
		CHECK(!dhcpd_state.configured && dhcpd_start(),
		      "management-subnet changes resync unconfigured DHCPD defaults");
		CHECK(dhcpd_state.pool_start[2] == 10 && dhcpd_state.pool_start[3] == 100
		      && dhcpd_state.pool_end[3] == 115,
		      "the default pool follows the current management subnet");
	}

	reset();
	CHECK(dhcpd_valid_config(), "default DHCPD configuration is valid");
	CHECK(dhcpd_pool_set(start, end), "a valid two-address pool is accepted");
	CHECK(dhcpd_start(), "DHCPD starts with a valid configuration");
	CHECK(request(1, mac, 0) > sizeof(*p), "DISCOVER produces an OFFER");
	CHECK(request(1, mac, 0) >= 300, "OFFER is padded to the DHCP minimum packet length");
	CHECK(dhcpd_output_unicast && !memcmp(dhcpd_output_mac, mac, 6)
	      && !memcmp(dhcpd_output_ip, offered, 4),
	      "OFFER requests L2 and IPv4 unicast to the offered client");
	CHECK(p->op == 2 && p->yiaddr[0] == 192 && p->yiaddr[3] == 100,
	      "the first free address is offered");
	CHECK(dhcpd_lease_count() == 1 && dhcpd_state.leases[0].state == DHCPD_LEASE_OFFERED,
	      "OFFERED leases are recorded");
	CHECK(o[0] == 53 && o[2] == 2, "response contains DHCPOFFER type");
	request_flags = 0x8000;
	CHECK(request(1, mac, 0) > 0 && !dhcpd_output_unicast,
	      "a client broadcast flag keeps OFFER on L2 broadcast");
	CHECK(p->flags == HTONS(0x8000),
	      "broadcast flag is preserved in the BOOTREPLY header");
	request_flags = 0;

	CHECK(request(3, mac, offered) > sizeof(*p), "REQUEST produces an ACK");
	CHECK(p->op == 2 && p->yiaddr[3] == 100, "ACK retains the offered address");
	CHECK(dhcpd_state.leases[0].state == DHCPD_LEASE_BOUND,
	      "accepted requests become BOUND");
	CHECK(o[0] == 53 && o[2] == 5, "response contains DHCPACK type");
	CHECK(dhcpd_netmask_set(dhcpd_state.netmask)
	      && dhcpd_gateway_set(dhcpd_state.gateway)
	      && dhcpd_lease_count() == 1,
	      "unchanged network options preserve active leases");

	CHECK(request(3, mac, wrong) > sizeof(*p) && o[0] == 53 && o[2] == 6,
	      "a wrong requested address receives DHCPNAK");
	CHECK(!dhcpd_output_unicast, "DHCPNAK is not sent as an IP unicast");
	CHECK(request(3, mac, 0) > sizeof(*p) && o[0] == 53 && o[2] == 5,
	      "a renewal without Option 50 uses ciaddr and receives DHCPACK");
	release_server_id_valid = 0;
	request(7, mac, 0);
	CHECK(dhcpd_lease_count() == 1, "RELEASE with the wrong server identifier is ignored");
	release_server_id_valid = 1;
	release_ciaddr_valid = 0;
	request(7, mac, 0);
	CHECK(dhcpd_lease_count() == 1, "RELEASE with the wrong client address is ignored");
	release_ciaddr_valid = 1;
	request(7, mac, 0);
	CHECK(dhcpd_lease_count() == 0, "RELEASE removes the lease");

	reset();
	CHECK(dhcpd_pool_set(start, end) && dhcpd_start(), "server starts for DECLINE test");
	request(1, mac, 0);
	request(4, mac2, offered);
	CHECK(dhcpd_state.leases[0].state == DHCPD_LEASE_OFFERED,
	      "an unrelated client cannot decline another client's OFFER");
	request(4, mac, offered);
	CHECK(dhcpd_lease_count() == 1 && dhcpd_state.leases[0].state == DHCPD_LEASE_DECLINED,
	      "DECLINE keeps the rejected address occupied as quarantined");
	CHECK(request(1, mac2, 0) > sizeof(*p) && p->yiaddr[3] == 101,
	      "DECLINE quarantines the rejected address");
	dhcpd_stop();
	CHECK(dhcpd_lease_count() == 0 && dhcpd_state.leases[0].state == DHCPD_LEASE_FREE,
	      "stopping DHCPD clears active and quarantined leases");

	reset();
	CHECK(dhcpd_pool_set(start, end) && dhcpd_start(), "server restarts for exclusivity test");
	request(1, mac, 0);
	request(1, mac2, 0);
	CHECK(dhcpd_lease_count() == 2, "all addresses in the pool can be offered");
	CHECK(request(1, mac3, 0) == 0, "pool exhaustion sends no OFFER");
	CHECK(dhcpd_lease_count() == 2, "pool exhaustion does not create a lease");
	dhcpd_state.leases[0].remaining = 1;
	ticks = SYS_TICK_HZ;
	dhcpd_tick();
	CHECK(dhcpd_lease_count() == 1, "offer expiry releases one address");
	dhcpd_stop();
	start[3] = 110;
	end[3] = 111;
	CHECK(dhcpd_pool_set(start, end) && dhcpd_lease_count() == 0,
	      "changing the pool while stopped clears old leases");
	CHECK(!dhcpd_state.enabled && !conn.lport, "stop releases the UDP socket");

	reset();
	start[3] = 0;
	end[3] = 10;
	CHECK(!dhcpd_pool_set(start, end), "network address cannot be in the pool");
	start[3] = 254;
	end[3] = 255;
	CHECK(!dhcpd_pool_set(start, end), "broadcast address cannot be in the pool");
	start[3] = 100;
	end[3] = 101;
	dhcp_state.state = DHCP_LEASING;
	CHECK(dhcpd_pool_set(start, end) && dhcpd_start(), "DHCPD can start while DHCP client state is active");
	CHECK(stop_client_calls == 1 && dhcp_state.state == DHCP_OFF,
	      "starting DHCPD stops the DHCP client");

	printf("DHCPD tests passed\n");
	return 0;
}
