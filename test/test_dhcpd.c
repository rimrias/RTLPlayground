#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include "rtl837x_common.h"
#include "dhcp.h"
#include "dhcpd.h"
#include "dns.h"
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
uint8_t uip_buf[UIP_CONF_BUFFER_ALLOC_SIZE];
uint16_t uip_len;
uint8_t uip_flags;
void *uip_appdata = buf;
volatile uint32_t ticks;
uip_ipaddr_t uip_hostaddr, uip_draddr, uip_netmask;
uint16_t management_vlan, rx_packet_vlan;
uint8_t sfr_data[4];
struct dhcp_state dhcp_state;
struct dns_state dns_state;
static struct uip_udp_conn conn;
static uint8_t valid_vlans[4095];
static uint16_t send_len;
static uint16_t request_flags;
static uint8_t request_server_id_valid;
static uint8_t release_server_id_valid;
static uint8_t release_ciaddr_valid;
static uint16_t process_calls;
static uint16_t service_arp_calls;
static uint16_t dhcp_output_calls;
static uint16_t packet_output_calls;
static uint16_t packet_output_vlan;
static bool keep_service_output;
static char output[256];
static uint16_t output_len;

void timer_set(struct timer *t, clock_time_t interval);

int8_t vlan_get(uint16_t vlan)
{
	if (vlan >= sizeof(valid_vlans))
		return -1;
	sfr_data[0] = valid_vlans[vlan] ? 2 : 0;
	sfr_data[1] = sfr_data[2] = sfr_data[3] = 0;
	return 0;
}

struct uip_udp_conn *uip_udp_new(uip_ipaddr_t *addr, uint16_t port)
{
	(void)addr;
	conn.rport = port;
	return &conn;
}
void uip_send(const void *data, uint16_t len) { (void)data; send_len = len; }
void uip_process(uint8_t flag)
{
	(void)flag;
	process_calls++;
	if (!keep_service_output)
		uip_len = 0;
}
void uip_arp_service_input(void)
{
	service_arp_calls++;
	if (!keep_service_output)
		uip_len = 0;
}
void uip_arp_dhcp_output(void)
{
	dhcp_output_calls++;
}
void tcpip_output(void)
{
	packet_output_calls++;
	packet_output_vlan = management_vlan;
}
void write_char(char c)
{
	if (output_len < sizeof(output) - 1) {
		output[output_len++] = c;
		output[output_len] = 0;
	}
}
void print_string(const char *s)
{
	while (*s)
		write_char(*s++);
}
void print_byte(uint8_t value) { (void)value; }
void print_short(uint16_t value) { (void)value; }
void print_long(uint32_t value) { (void)value; }
static void output_number(uint32_t value)
{
	char digits[10];
	uint8_t count = 0;
	do {
		digits[count++] = '0' + value % 10;
		value /= 10;
	} while (value);
	while (count)
		write_char(digits[--count]);
}
void itoa(uint8_t value) { output_number(value); }
void itoa_short(uint16_t value) { output_number(value); }

static void reset(void)
{
	uint8_t host[4] = { 192, 168, 2, 2 };
	uint8_t mask[4] = { 255, 255, 255, 0 };
	uint8_t gw[4] = { 192, 168, 2, 1 };
	memset(&dhcpd_state, 0xa5, sizeof(dhcpd_state));
	memset(&dhcpd_config, 0xa5, sizeof(dhcpd_config));
	memcpy((uint8_t *)uip_hostaddr, host, 4);
	memcpy((uint8_t *)uip_netmask, mask, 4);
	memcpy((uint8_t *)uip_draddr, gw, 4);
	memset(buf, 0, sizeof(buf));
	memset(uip_buf, 0, sizeof(uip_buf));
	memset(&conn, 0, sizeof(conn));
	memset(&dns_state, 0, sizeof(dns_state));
	memset(valid_vlans, 0, sizeof(valid_vlans));
	valid_vlans[1] = 1;
	memset(sfr_data, 0, sizeof(sfr_data));
	management_vlan = 1;
	rx_packet_vlan = 1;
	ticks = 0;
	send_len = 0;
	dhcp_state.state = DHCP_OFF;
	request_flags = 0;
	request_server_id_valid = 1;
	release_server_id_valid = 1;
	release_ciaddr_valid = 1;
	process_calls = 0;
	service_arp_calls = 0;
	dhcp_output_calls = 0;
	packet_output_calls = 0;
	packet_output_vlan = 0;
	keep_service_output = false;
	output_len = 0;
	output[0] = 0;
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
		uint8_t ciaddr[4];
		dhcpd_lease_address(0, ciaddr);
		memcpy(p->ciaddr, ciaddr, 4);
	}
	p->cookie[0] = 0x63; p->cookie[1] = 0x82;
	p->cookie[2] = 0x53; p->cookie[3] = 0x63;
	*o++ = 53; *o++ = 1; *o++ = type;
	if (type == 4 || type == 7 || (type == 3 && request_server_id_valid)) {
		*o++ = 54; *o++ = 4;
		memcpy(o, (uint8_t *)uip_hostaddr, 4);
		if (type == 7 && !release_server_id_valid)
			o[3] ^= 1;
		if (type == 3 && request_server_id_valid != 1)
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

static uint16_t reply_option(uint8_t code, uint8_t *value, uint8_t *length)
{
	uint8_t *p = buf + sizeof(struct packet);
	uint16_t left = send_len - sizeof(struct packet);
	while (left) {
		uint8_t option = *p++;
		left--;
		if (!option)
			continue;
		if (option == 255)
			return 0;
		if (!left)
			return 0;
		uint8_t option_length = *p++;
		left--;
		if (option_length > left)
			return 0;
		if (option == code) {
			*length = option_length;
			memcpy(value, p, option_length);
			return option_length;
		}
		p += option_length;
		left -= option_length;
	}
	return 0;
}

int main(void)
{
	static const uint8_t mac[6] = { 0x02, 0x00, 0x00, 0x00, 0x00, 0x01 };
	static const uint8_t mac2[6] = { 0x02, 0x00, 0x00, 0x00, 0x00, 0x02 };
	uint8_t start[4] = { 192, 168, 2, 100 };
	uint8_t end[4] = { 192, 168, 2, 101 };
	uint8_t offered[4] = { 192, 168, 2, 100 };
	uint8_t wrong[4] = { 192, 168, 2, 99 };
	uint8_t option[32], option_length;
	struct packet *p = (struct packet *)buf;
	uint8_t *o = buf + sizeof(*p);

	reset();
	CHECK(!dhcpd_state.conn && !dhcpd_lease_count() && !dhcpd_output_unicast,
	      "DHCPD initialization clears runtime and output state");
	CHECK(dhcpd_config.first == 100 && dhcpd_config.count == DHCPD_POOL_DEFAULT
	      && dhcpd_config.vlan_hi == 0 && dhcpd_config.vlan_lo == 0,
	      "reference defaults select .100 through .107 on the management VLAN");
	dhcpd_status();
	CHECK(!strcmp(output,
	      "DHCPD off, service 192.168.2.2, VLAN 1, pool "
	      "192.168.2.100-192.168.2.107, leases 0/254\n"),
	      "DHCPD status reports service, VLAN, pool, and capacity consistently");
	CHECK(((uint16_t)dhcpd_config.lease_hi << 8 | dhcpd_config.lease_lo) == 3600,
	      "the default lease remains one hour");
	CHECK(dhcpd_lease_set(1) && dhcpd_lease_set(65535)
	      && !dhcpd_lease_set(0) && !dhcpd_lease_set(65536),
	      "DHCPD accepts the reference 1-65535 second lease range");
	{
		static const char valid[] =
			"00000e1000000000000000000000000000000000016400";
		char candidate[sizeof(valid) + 2];
		struct dhcpd_config original;
		uint8_t i;

		CHECK(dhcpd_configure((const uint8_t *)valid),
		      "the full encoded DHCPD settings format is accepted");
		memcpy(&original, &dhcpd_config, sizeof(original));

		strcpy(candidate, valid); candidate[4] = '0'; candidate[5] = '0';
		candidate[6] = '0'; candidate[7] = '0';
		CHECK(!dhcpd_configure((const uint8_t *)candidate)
		      && !memcmp(&original, &dhcpd_config, sizeof(original)),
		      "zero lease time is rejected without changing settings");

		strcpy(candidate, valid); candidate[40] = '0'; candidate[41] = '0';
		CHECK(!dhcpd_configure((const uint8_t *)candidate)
		      && !memcmp(&original, &dhcpd_config, sizeof(original)),
		      "pool host zero is rejected atomically");

		strcpy(candidate, valid); candidate[42] = '0'; candidate[43] = '0';
		CHECK(!dhcpd_configure((const uint8_t *)candidate)
		      && !memcmp(&original, &dhcpd_config, sizeof(original)),
		      "pool count zero is rejected atomically");

		strcpy(candidate, valid); candidate[40] = '0'; candidate[41] = '2';
		candidate[42] = '0'; candidate[43] = '1';
		CHECK(!dhcpd_configure((const uint8_t *)candidate)
		      && !memcmp(&original, &dhcpd_config, sizeof(original)),
		      "a pool containing only the service address is rejected atomically");

		strcpy(candidate, valid);
		memcpy(candidate + 16, "c0a80b01", 8);
		CHECK(!dhcpd_configure((const uint8_t *)candidate)
		      && !memcmp(&original, &dhcpd_config, sizeof(original)),
		      "a gateway outside the service /24 is rejected atomically");

		strcpy(candidate, valid);
		memcpy(candidate + 16, "c0a80202", 8);
		CHECK(!dhcpd_configure((const uint8_t *)candidate)
		      && !memcmp(&original, &dhcpd_config, sizeof(original)),
		      "a gateway equal to the service address is rejected atomically");

		strcpy(candidate, valid);
		candidate[44] = '0'; candidate[45] = '3';
		CHECK(!dhcpd_configure((const uint8_t *)candidate)
		      && !memcmp(&original, &dhcpd_config, sizeof(original)),
		      "an unknown Option 43 mode is rejected atomically");

		strcpy(candidate, valid);
		candidate[44] = '0'; candidate[45] = '1';
		CHECK(!dhcpd_configure((const uint8_t *)candidate)
		      && !memcmp(&original, &dhcpd_config, sizeof(original)),
		      "Option 43 mode without data is rejected atomically");

		strcpy(candidate, valid);
		candidate[44] = '0'; candidate[45] = '2';
		candidate[46] = '0'; candidate[47] = '0'; candidate[48] = 0;
		CHECK(!dhcpd_configure((const uint8_t *)candidate)
		      && !memcmp(&original, &dhcpd_config, sizeof(original)),
		      "non-printable ASCII Option 43 is rejected atomically");

		strcpy(candidate, valid);
		candidate[0] = '0'; candidate[1] = 'f';
		candidate[2] = 'f'; candidate[3] = 'f';
		CHECK(!dhcpd_configure((const uint8_t *)candidate)
		      && !memcmp(&original, &dhcpd_config, sizeof(original)),
		      "VLAN 4095 is rejected atomically");

		CHECK(dhcpd_start(), "the server starts from valid encoded settings");
		strcpy(candidate, valid);
		candidate[42] = '0'; candidate[43] = '8';
		for (i = 0; i < 32; i++)
			CHECK(!dhcpd_configure((const uint8_t *)candidate)
			      && !memcmp(&original, &dhcpd_config, sizeof(original)),
			      "repeated running-pool changes are rejected without state damage");
	}

	{
		uint8_t configured_host[4] = { 192, 168, 10, 247 };
		uint8_t configured_gw[4] = { 192, 168, 10, 1 };
		reset();
		memcpy((uint8_t *)uip_hostaddr, configured_host, 4);
		memcpy((uint8_t *)uip_draddr, configured_gw, 4);
		CHECK(dhcpd_valid_config() && dhcpd_start(),
		      "zero-valued service settings follow the current management network");
		{
			uint8_t service[4];
			dhcpd_service_address(service);
			CHECK(!memcmp(service, configured_host, 4),
		      "the default server address follows the management address");
		}
	}

	reset();
	CHECK(dhcpd_netmask_set((uint8_t *)uip_netmask)
	      && dhcpd_valid_config(),
	      "the DHCP server requires the current /24 netmask");
	{
		uint8_t invalid_mask[4] = { 255, 0, 255, 0 };
		CHECK(!dhcpd_netmask_set(invalid_mask),
		      "a non-/24 DHCPD netmask is rejected");
		memcpy((uint8_t *)uip_netmask, invalid_mask, 4);
		CHECK(!dhcpd_valid_config(),
		      "a non-/24 management netmask cannot start DHCPD");
	}
	reset();
	{
		uint8_t only_reserved[2][4] = {
			{ 192, 168, 2, 1 },
			{ 192, 168, 2, 2 }
		};
		CHECK(!dhcpd_pool_set(only_reserved[0], only_reserved[1]),
		      "a pool containing only server and gateway addresses is rejected");
		start[3] = 1;
		end[3] = 3;
		CHECK(dhcpd_pool_set(start, end),
		      "reserved addresses may be inside a pool when one address remains usable");
		CHECK(dhcpd_start(), "the server starts with a reserved-inclusive pool");
		CHECK(request(1, mac, 0) > 0 && p->yiaddr[3] == 3,
		      "allocation skips the server and gateway addresses");
	}

	reset();
	start[3] = 100;
	end[3] = 101;
	CHECK(dhcpd_pool_set(start, end) && dhcpd_start(),
	      "server starts for gateway reservation test");
	request(1, mac, 0);
	CHECK(dhcpd_lease_count() == 1 && dhcpd_state.leases[0].state == DHCPD_LEASE_OFFERED,
	      "the first address is leased before a gateway change");
	start[3] = 100;
	CHECK(dhcpd_gateway_set(start) && !dhcpd_lease_count()
	      && dhcpd_state.leases[0].state == DHCPD_LEASE_FREE,
	      "changing the effective gateway clears a lease on the newly reserved slot");
	CHECK(request(1, mac2, 0) && p->yiaddr[3] == 101,
	      "the new gateway is skipped while the next slot remains usable");
	{
		static const uint8_t changed[] =
			"0000" "0e10" "00000000" "c0a80265" "00000000" "00000000"
			"640200";
		CHECK(dhcpd_configure(changed) && !dhcpd_lease_count()
		      && dhcpd_state.leases[1].state == DHCPD_LEASE_FREE,
		      "encoded settings clear a lease moved into the gateway slot");
		CHECK(request(1, mac, 0) && dhcpd_lease_count() == 1,
		      "the old gateway slot is reusable after the gateway moves again");
		CHECK(dhcpd_configure(changed) && dhcpd_lease_count() == 1,
		      "unchanged encoded settings preserve existing leases");
		CHECK(request(3, mac, offered) > 0
		      && dhcpd_state.leases[0].state == DHCPD_LEASE_BOUND,
		      "the reusable address is bound before the blocking test");
		start[3] = 100;
		CHECK(!dhcpd_gateway_set(start) && dhcpd_lease_count() == 1
		      && dhcpd_config.gateway[3] == 101,
		      "a CLI gateway change onto a bound address is rejected atomically");
		{
			static const uint8_t blocked[] =
				"0000" "0e10" "00000000" "c0a80264" "00000000"
				"00000000" "640200";
			CHECK(!dhcpd_configure(blocked) && dhcpd_lease_count() == 1
			      && dhcpd_config.gateway[3] == 101
			      && dhcpd_state.leases[0].state == DHCPD_LEASE_BOUND,
			      "encoded settings cannot move the gateway onto a bound address");
		}
	}

	reset();
	start[3] = 100;
	end[3] = 101;
	CHECK(dhcpd_pool_set(start, end), "a valid two-address pool is accepted");
	CHECK(dhcpd_start(), "DHCPD starts with a valid configuration");
	CHECK(request(1, mac, 0) > sizeof(*p), "DISCOVER produces an OFFER");
	CHECK(request(1, mac, 0) >= 300, "OFFER is padded to the DHCP minimum packet length");
	CHECK(!dhcpd_output_unicast && !memcmp(dhcpd_output_mac, mac, 6),
	      "OFFER remains an IPv4/L2 broadcast");
	CHECK(p->op == 2 && p->yiaddr[0] == 192 && p->yiaddr[3] == 100,
	      "the first usable address is offered");
	CHECK(dhcpd_lease_count() == 1 && dhcpd_state.leases[0].state == DHCPD_LEASE_OFFERED
	      && dhcpd_state.leases[0].remaining == DHCPD_OFFER_TIME,
	      "OFFERED leases are recorded with the 30-second hold time");
	CHECK(o[0] == 53 && o[2] == 2, "response contains DHCPOFFER type");
	request_flags = 0x8000;
	CHECK(request(1, mac, 0) > 0 && !dhcpd_output_unicast,
	      "broadcast flag does not force an OFFER unicast");
	CHECK(p->flags == HTONS(0x8000),
	      "broadcast flag is preserved in the BOOTREPLY header");
	request_flags = 0;

	request_server_id_valid = 1;
	CHECK(request(3, mac, offered) > sizeof(*p), "REQUEST produces an ACK");
	CHECK(p->op == 2 && p->yiaddr[3] == 100,
	      "ACK retains the offered address");
	CHECK(dhcpd_state.leases[0].state == DHCPD_LEASE_BOUND,
	      "accepted requests become BOUND");
	CHECK(o[0] == 53 && o[2] == 5, "response contains DHCPACK type");
	CHECK(!dhcpd_output_unicast,
	      "initial ACK remains broadcast without ciaddr");

	request_server_id_valid = 0;
	CHECK(request(3, mac, wrong) == 0,
	      "a REQUEST without a server identifier does not receive DHCPNAK");
	request_server_id_valid = 2;
	CHECK(request(3, mac, wrong) == 0,
	      "a REQUEST selecting another server is ignored");
	request_server_id_valid = 1;
	CHECK(request(3, mac, wrong) > sizeof(*p) && o[0] == 53 && o[2] == 6,
	      "a wrong requested address selecting this server receives DHCPNAK");
	CHECK(!dhcpd_output_unicast, "DHCPNAK remains broadcast");
	CHECK(request(3, mac, 0) > sizeof(*p) && o[0] == 53 && o[2] == 5
	      && dhcpd_output_unicast,
	      "a renewal with ciaddr receives a unicast DHCPACK");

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
	CHECK(dhcpd_state.leases[0].state == DHCPD_LEASE_DECLINED
	      && dhcpd_state.leases[0].remaining == DHCPD_DECLINE_TIME,
	      "DECLINE quarantines the address for 600 seconds");

	dhcpd_stop();
	CHECK(dhcpd_lease_count() == 1 && dhcpd_state.leases[0].state == DHCPD_LEASE_DECLINED,
	      "stopping DHCPD retains explicit lease state until cleared");
	CHECK(!dhcpd_gateway_set(start)
	      && dhcpd_state.leases[0].state == DHCPD_LEASE_DECLINED,
	      "a gateway change onto a declined address is rejected");
	CHECK(dhcpd_clear_mac(mac), "an active or quarantined MAC can be cleared");
	memcpy(dhcpd_state.leases[0].mac, mac, 6);
	dhcpd_state.leases[0].remaining = 1;
	dhcpd_state.leases[0].state = DHCPD_LEASE_BOUND;
	ticks = SYS_TICK_HZ;
	dhcpd_tick();
	CHECK(!dhcpd_lease_count(),
	      "retained leases continue to expire while the server is stopped");

	{
		static const uint8_t settings[] =
			"0008" "1c20" "c0a80a78" "c0a80afe" "01010101" "08080808"
			"6402" "01" "000102";
		reset();
		CHECK(dhcpd_configure(settings)
		      && !dhcpd_valid_config() && !dhcpd_start()
		      && !dhcpd_state.enabled && !dhcpd_state.conn,
		      "an uncreated service VLAN cannot start DHCPD");
		valid_vlans[8] = 1;
		CHECK(dhcpd_start(),
		      "reference-style encoded service settings are accepted");
		CHECK(request(1, mac, 0) && reply_option(43, option, &option_length)
		      && option_length == 3 && option[0] == 0 && option[2] == 2,
		      "DHCP Option 43 is emitted in hexadecimal mode");
		{
			struct uip_udpip_hdr *ip = (struct uip_udpip_hdr *)
						   (uip_buf + UIP_LLH_LEN);
			uint8_t original_host[4];
			memcpy(original_host, (uint8_t *)uip_hostaddr, 4);
			memset(uip_buf, 0, sizeof(uip_buf));
			uip_buf[UIP_LLH_LEN - 2] = 0x08;
			uip_buf[UIP_LLH_LEN - 1] = 0x00;
			ip->vhl = 0x45;
			ip->proto = UIP_PROTO_UDP;
			ip->srcport = HTONS(DHCPD_CLIENT_PORT);
			ip->destport = HTONS(DHCPD_SERVER_PORT);
			uip_len = UIP_LLH_LEN + UIP_IPUDPH_LEN;
			rx_packet_vlan = 1;
			CHECK(!dhcpd_input() && !process_calls,
			      "DHCP service ignores packets on the management VLAN");
			rx_packet_vlan = 8;
			keep_service_output = true;
			CHECK(dhcpd_input() && process_calls == 1
			      && !memcmp((uint8_t *)uip_hostaddr, original_host, 4)
			      && packet_output_calls == 1
			      && packet_output_vlan == 8
			      && management_vlan == 1,
			      "DHCP service processes its selected VLAN and restores the host address");
			uip_buf[UIP_LLH_LEN - 2] = 0x08;
			uip_buf[UIP_LLH_LEN - 1] = 0x06;
			uip_len = UIP_LLH_LEN + sizeof(struct uip_udpip_hdr);
			CHECK(dhcpd_input() && service_arp_calls == 1
			      && packet_output_calls == 2
			      && packet_output_vlan == 8
			      && management_vlan == 1,
			      "the alternate service VLAN answers ARP through its service path");
			keep_service_output = false;
		}
	}

	{
		uint8_t unique_mac[6] = { 0x02, 0x00, 0x00, 0x00, 0x00, 0x00 };
		uint16_t n, replies = 0;
		reset();
		start[3] = 1;
		end[3] = 254;
		CHECK(dhcpd_pool_set(start, end) && dhcpd_start(),
		      "a full 254-candidate /24 pool starts");
		for (n = 0; n < 253; n++) {
			unique_mac[4] = n >> 8;
			unique_mac[5] = n;
			replies += request(1, unique_mac, 0) != 0;
		}
		CHECK(replies == 252 && dhcpd_lease_count() == 252,
		      "all usable addresses are allocated while server and gateway are skipped");
		CHECK(dhcpd_state.leases[253].state == DHCPD_LEASE_OFFERED
		      && dhcpd_state.leases[0].state == DHCPD_LEASE_FREE,
		      "lease indices beyond signed 8-bit range remain valid");
	}

	reset();
	start[3] = 100;
	end[3] = 101;
	CHECK(dhcpd_pool_set(start, end) && dhcpd_start(),
	      "server starts before management gateway collision test");
	request(1, mac, 0);
	request(3, mac, start);
	CHECK(dhcpd_state.leases[0].state == DHCPD_LEASE_BOUND,
	      "the pool address is bound before stopping");
	dhcpd_stop();
	memcpy((uint8_t *)uip_draddr, start, 4);
	CHECK(!dhcpd_start() && !dhcpd_state.enabled
	      && dhcpd_state.leases[0].state == DHCPD_LEASE_BOUND,
	      "a management gateway moved onto a bound lease blocks DHCPD restart");
	CHECK(!memcmp((uint8_t *)uip_draddr, start, 4),
	      "a rejected restart does not alter the management gateway");

	reset();
	start[3] = 100;
	end[3] = 101;
	CHECK(dhcpd_pool_set(start, end) && dhcpd_start(),
	      "server starts before management gateway offer test");
	request(1, mac, 0);
	CHECK(dhcpd_state.leases[0].state == DHCPD_LEASE_OFFERED,
	      "the pool address is offered before stopping");
	dhcpd_stop();
	memcpy((uint8_t *)uip_draddr, start, 4);
	CHECK(dhcpd_start() && dhcpd_lease_count() == 0,
	      "restart clears an uncommitted offer moved into the gateway slot");
	CHECK(request(1, mac2, 0) && p->yiaddr[3] == 101,
	      "restart skips the new management gateway");

	reset();
	start[3] = 100;
	end[3] = 101;
	CHECK(dhcpd_pool_set(start, end) && dhcpd_start(), "server restarts for exclusivity test");
	request(1, mac, 0);
	dhcpd_state.leases[0].remaining = 1;
	ticks = SYS_TICK_HZ;
	dhcpd_tick();
	CHECK(dhcpd_lease_count() == 0, "offer expiry releases one address");
	dhcpd_stop();
	dhcp_state.state = DHCP_LEASING;
	CHECK(!dhcpd_start() && !dhcpd_state.enabled
	      && dhcp_state.state == DHCP_LEASING,
	      "an active DHCP client blocks DHCPD without being stopped");

	printf("DHCPD tests passed\n");
	return 0;
}
