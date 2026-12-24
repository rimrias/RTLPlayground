/*
 * test_page_json.c - the JSON generators of httpd/page_impl.c, fed by the
 * table code of rtl837x_port.c over the simulated engine. Both modules are
 * compiled unmodified, so what the web page shows is checked against what
 * the CLI configured, through the same bytes the switch would hold.
 */
#include <stdint.h>
#include <stdio.h>
#include <string.h>
#include <stdlib.h>

#include "rtl837x_common.h"
#include "rtl837x_regs.h"
#include "rtl837x_port.h"
#include "machine.h"
#include "page_impl.h"
#include "rtl837x_loop.h"
#include "dhcpd.h"
#include "uip.h"
#include <test/support.h>
#include <test/hw_mock.h>

extern uint8_t  outbuf[TCP_OUTBUF_SIZE];
extern uint16_t slen;
extern uint8_t  vlan_names[VLAN_NAMES_SIZE];
extern uint16_t vlan_ptr;
extern uint16_t management_vlan;
extern const struct machine machine;

/* The response body: what follows the blank line after the header. */
static const char *body(void)
{
	outbuf[slen < TCP_OUTBUF_SIZE ? slen : TCP_OUTBUF_SIZE - 1] = 0;
	const char *p = strstr((const char *)outbuf, "\r\n\r\n");
	return p ? p + 4 : (const char *)outbuf;
}

static int has(const char *needle) { return strstr(body(), needle) != 0; }

static int count(const char *needle)
{
	int n = 0;
	for (const char *p = body(); (p = strstr(p, needle)); p += strlen(needle))
		n++;
	return n;
}

/* Brackets and braces balance outside strings, quotes pair up. */
static int balanced(void)
{
	int depth = 0, instr = 0;
	for (const char *p = body(); *p; p++) {
		if (*p == '"') { instr = !instr; continue; }
		if (instr) continue;
		if (*p == '{' || *p == '[') depth++;
		if (*p == '}' || *p == ']') depth--;
		if (depth < 0) return 0;
	}
	return depth == 0 && !instr;
}

static void name_vlan(uint16_t vid, const char *name)
{
	static const char h[] = "0123456789abcdef";
	vlan_names[vlan_ptr++] = h[(vid >> 8) & 0xf];
	vlan_names[vlan_ptr++] = h[(vid >> 4) & 0xf];
	vlan_names[vlan_ptr++] = h[vid & 0xf];
	while (*name) vlan_names[vlan_ptr++] = *name++;
	vlan_names[vlan_ptr++] = ' ';
	vlan_names[vlan_ptr] = 0;
}

static void make_vlan(uint16_t vid, uint16_t members, uint16_t tagged)
{
	vlan_settings.vlan = vid;
	vlan_settings.members = members;
	vlan_settings.tagged = tagged;
	vlan_create();
}

static void t_vlan(void)
{
	printf("[test] /vlan.json shows what vlan_create and pvid wrote\n");
	hw_reset(); out_reset(); vlan_ptr = 0; vlan_names[0] = 0;
	make_vlan(10, 0x0015, 0x0004);
	name_vlan(10, "lab");
	port_pvid_set(0, 10);
	port_pvid_set(2, 10);
	port_pvid_set(4, 20);
	send_vlan(10);
	char want[32];
	snprintf(want, sizeof want, "\"untagged_members\":[");
	CHECK(has(want), "untagged_members is the entry word");
	CHECK(has("\"name\":\"lab\""), "name comes from the name table");
	CHECK(has("\"pvid\":[1,3]"), "pvid array has ports 1 and 3, not 5");
	CHECK(balanced(), "valid JSON");
}

static void t_vlanlist(void)
{
	printf("[test] /vlanlist.json lists the VLANs that exist\n");
	hw_reset(); out_reset(); vlan_ptr = 0; vlan_names[0] = 0;
	make_vlan(10, 0x0015, 0x0004);
	make_vlan(20, 0x00f0, 0x0000);
	make_vlan(4094, 0x0001, 0x0000);
	name_vlan(10, "lab");
	name_vlan(4094, "top");
	management_vlan = 10;
	send_vlanlist();
	CHECK(has("\"mgmt\":10"), "management VLAN");
	CHECK(has("{\"id\":10,\"name\":\"lab\"}"), "VLAN 10 with its name");
	CHECK(has("{\"id\":20,\"name\":\"\"}"), "VLAN 20 without a name");
	CHECK(has("{\"id\":4094,\"name\":\"top\"}"), "VLAN 4094 is the last one listed");
	CHECK(count("\"id\":") == 3, "and nothing else");
	CHECK(balanced(), "valid JSON");
	vlan_delete(20);
	send_vlanlist();
	CHECK(count("\"id\":") == 2 && !has("\"id\":20"), "a deleted VLAN drops out");
	management_vlan = 1;
}

static const uint8_t base_mac[6] = { 0x00, 0x11, 0x22, 0x33, 0x44, 0x00 };

static void put(uint16_t idx, uint8_t last, uint16_t vid, uint8_t logicalport, bool st)
{
	uint8_t m[6];
	memcpy(m, base_mac, 6);
	m[5] = last;
	hw_l2_put(idx, m, vid, logicalport, st);
}

static void t_l2(void)
{
	printf("[test] /l2.json walks the table\n");
	hw_reset(); out_reset();
	put(0x010, 0x01, 1, 4, false);
	put(0x020, 0x02, 2, CPU_LOGICAL_PORT, true);
	put(0x8f0, 0x03, 1, 7, false);
	hw_reg_set(RTL837x_TBL_DATA_0, 1u << 18);
	send_l2(0);
	CHECK(count("\"mac\":") == 4, "three entries, and the first one again: that repeat is how the page sees the wrap");
	CHECK(count("\"idx\":\"0010\"") == 2 && strstr(body(), "\"idx\":\"0010\"}]"), "the repeat closes the list");
	CHECK(has("{\"vlan\":\"001\",\"mac\":\"00:11:22:33:44:01\",\"type\":\"l\",\"port\":5,\"lag\":0,\"idx\":\"0010\"}"), "learned entry, VLAN, port and index");
	CHECK(has("\"mac\":\"00:11:22:33:44:02\",\"type\":\"s\",\"port\":0"), "static entry on the CPU port");
	CHECK(has("\"idx\":\"08f0\""), "an index above 0x800 keeps its high bit");
	CHECK(balanced(), "valid JSON");

	out_reset();
	send_l2(0x100);
	const char *b = body();
	CHECK(strstr(b, "44:03") && strstr(b, "44:03") < strstr(b, "44:01"), "starting at 0x100 lists 0x8f0 first and wraps");
	CHECK(count("\"mac\":") == 4 && count("44:03") == 2, "and still finds all three before repeating 0x8f0");
}

/* Walk the table the way the page does: ask for the index after the last
 * entry of each page until an index comes back that was seen before. */
static void t_l2_page(void)
{
	printf("[test] /l2.json pages the way the web page walks it\n");
	hw_reset(); out_reset();
	for (int i = 0; i < 40; i++)
		put(0x100 + i * 3, 0x10 + i, 1, i % 8, false);
	uint8_t seen[4096 / 8] = { 0 };
	int pages = 0, unique = 0, wrapped = 0, idx = 0, biggest = 0;
	while (!wrapped && pages < 10) {
		out_reset();
		send_l2(idx);
		pages++;
		if (slen > TCP_OUTBUF_SIZE || !balanced())
			break;
		if ((int)slen > biggest)
			biggest = slen;
		int n = 0, last = -1;
		for (const char *p = body(); (p = strstr(p, "\"idx\":\"")); p += 7) {
			int v = (int)strtol(p + 7, 0, 16);
			n++;
			if (seen[v >> 3] & (1 << (v & 7))) { wrapped = 1; break; }
			seen[v >> 3] |= 1 << (v & 7);
			unique++;
			last = v;
		}
		if (!n)
			break;
		idx = last + 1;
	}
	CHECK(wrapped, "the walk ends on a repeated index");
	CHECK(unique == 40, "and has visited every entry once");
	CHECK(pages == 2, "in two pages");
	CHECK(biggest <= TCP_OUTBUF_SIZE, "no page outgrows outbuf");
	CHECK(balanced(), "every page is valid JSON");
}

extern uint8_t flash_image[CONFIG_LEN];
extern uint32_t flash_bytes_read;

static void t_config(void)
{
	char cfg[301];

	printf("[test] /config reads the flash a chunk at a time\n");
	for (int i = 0; i < 300; i++)
		cfg[i] = (i % 20 == 19) ? '\n' : 'a' + i % 20;
	cfg[300] = 0;
	memset(flash_image, 0, sizeof(flash_image));
	memcpy(flash_image, cfg, 300);
	hw_reset(); out_reset();
	flash_bytes_read = 0;
	send_config();
	printf("      %u bytes read from the flash\n", (unsigned)flash_bytes_read);
	CHECK(!strcmp(body(), cfg), "the configuration is sent up to its NUL");
	CHECK(flash_bytes_read <= 2 * 256 + 300, "two chunks are scanned for the NUL, then the text is read");
}

static void t_status_macs(void)
{
	const char *p1, *end, *mac;

	printf("[test] /status.json reports the MAC addresses learned on each port\n");
	hw_reset(); out_reset();
	hw_reg_set(RTL837X_L2_LRN_PORT_CONSTRT_CNT + (1 << 2), 0x21);
	send_traffic();
	p1 = strstr(body(), "\"port\":2,");
	end = p1 ? strchr(p1, '}') : NULL;
	mac = p1 ? strstr(p1, "\"macs\":\"0x21\"") : NULL;
	CHECK(mac && mac < end, "port 1 shows its learned count");
	CHECK(has("\"macs\":\"0x0\""), "a port without learned addresses shows 0");
	CHECK(slen <= TCP_OUTBUF_SIZE, "fits the buffer");
	CHECK(balanced(), "valid JSON");
}

static void t_status_counters(void)
{
	printf("[test] /status.json prints 64-bit packet counters in full\n");
	hw_reset(); out_reset();
	hw_counter_set(0, STAT_COUNTER_TX_PKTS, 0x100000005ULL);
	hw_counter_set(0, STAT_COUNTER_RX_PKTS, 0x00000000000000ffULL);
	hw_counter_set(1, STAT_COUNTER_TX_PKTS, 0x00000001ffffffffULL);
	send_traffic();
	CHECK(has("\"txG\":\"0x100000005\""), "a counter past 2^32 keeps the zeros of its low word");
	CHECK(has("\"rxG\":\"0xff\""), "a small counter stays short");
	CHECK(has("\"txG\":\"0x1ffffffff\""), "a low word of all ones");
	out_reset();
	send_counters(1);
	CHECK(has("\"0x100000005\"") && has("\"0x0\""), "/counters.json prints them the same way");
	CHECK(slen <= TCP_OUTBUF_SIZE, "fits the buffer");
	CHECK(balanced(), "valid JSON");
}

static void t_loop(void)
{
	printf("[test] /loop.json reports probe and block state\n");
	hw_reset(); out_reset();
	loop_enabled = true;
	loop_probe_ports = PORT_BIT(0) | PORT_BIT(2);
	loop_blocked_ports = PORT_BIT(2);
	loop_detect_count = 3;
	loop_last_rx_port = 2;
	loop_interval_s = 7;
	send_loop();
	CHECK(has("\"available\":true"), "loop availability is exposed");
	CHECK(has("\"on\":true"), "loop detection is enabled");
	CHECK(has("\"count\":3"), "the detection counter is emitted");
	CHECK(has("\"interval\":7") && has("\"intervalMax\":65")
	      && !has("\"recovery\"") && !has("\"backend\""),
	      "ASIC interval is emitted without obsolete backend or recovery state");
	CHECK(has("\"lastRx\":3") && !has("\"lastTx\""),
	      "only the ASIC receive port is reported as a front-panel number");
	CHECK(has("\"probe\":true") && has("\"blocked\":true"), "probe and blocked state are present");
	CHECK(slen <= TCP_OUTBUF_SIZE, "fits the buffer");
	CHECK(balanced(), "valid JSON");

	loop_probe_ports = PORT_BIT(MACHINE_MAX_PORT);
	loop_blocked_ports = PORT_BIT(MACHINE_MAX_PORT);
	hw_reg_set(RTL837X_REG_LINKS_STS, PORT_BIT(MACHINE_MAX_PORT));
	out_reset();
	send_loop();
	{
		char needle[80];
		snprintf(needle, sizeof(needle), "\"port\":%u,\"name\":\"\",\"probe\":true,\"blocked\":true,\"link\":true",
			 machine.log_to_phys_port[MACHINE_MAX_PORT]);
		CHECK(has(needle), "bit 8 boolean fields are not truncated to false");
	}

}

static void t_dhcpd(void)
{
	printf("[test] /dhcpd.json reports configuration and occupied leases\n");
	hw_reset(); out_reset();
	memset(&dhcpd_state, 0, sizeof(dhcpd_state));
	memset(&dhcpd_config, 0, sizeof(dhcpd_config));
	dhcpd_option43_len = 0;
	dhcpd_state.enabled = DHCPD_READY;
	{
		const uint8_t host[4] = { 192, 168, 2, 2 };
		const uint8_t gw[4] = { 192, 168, 2, 1 };
		const uint8_t mask[4] = { 255, 255, 255, 0 };
		const uint8_t mac[6] = { 0x02, 0xaa, 0xbb, 0xcc, 0xdd, 0xee };
		const uint8_t mac2[6] = { 0x02, 0x11, 0x22, 0x33, 0x44, 0x55 };
		memcpy((uint8_t *)uip_hostaddr, host, 4);
		memcpy((uint8_t *)uip_netmask, mask, 4);
		dhcpd_config.first = 100;
		dhcpd_config.count = 4;
		memcpy(dhcpd_config.gateway, gw, 4);
		memcpy(dhcpd_state.leases[0].mac, mac, 6);
		dhcpd_state.leases[0].remaining = 600;
		dhcpd_state.leases[0].state = DHCPD_LEASE_BOUND;
		memcpy(dhcpd_state.leases[1].mac, mac2, 6);
		dhcpd_state.leases[1].remaining = 300;
		dhcpd_state.leases[1].state = DHCPD_LEASE_DECLINED;
		dhcpd_config.lease_hi = 3600 >> 8;
		dhcpd_config.lease_lo = 3600 & 0xff;
	}
	send_dhcpd(0);
	CHECK(has("\"on\":true") && has("\"poolStart\":\"192.168.2.100\""),
	      "DHCPD settings are emitted");
	CHECK(has("\"maximum\":254"), "DHCPD reports the 254-slot capacity");
	CHECK(has("\"mac\":\"02:aa:bb:cc:dd:ee\"") && has("\"ip\":\"192.168.2.100\""),
	      "active lease identity is emitted");
	CHECK(has("\"state\":\"bound\"") && has("\"remaining\":600"),
	      "lease state and remaining time are emitted");
	CHECK(has("\"used\":2") && has("\"state\":\"declined\"") && has("\"remaining\":300"),
	      "declined addresses are included in occupied lease reporting");
	CHECK(has("\"nextOffset\":0"),
	      "the first page ends pagination when all occupied leases were emitted");
	CHECK(balanced(), "valid JSON");

	memset(&dhcpd_state.leases, 0, sizeof(dhcpd_state.leases));
	dhcpd_config.first = 1;
	dhcpd_config.count = DHCPD_MAX_LEASES;
	for (uint16_t i = 0; i < DHCPD_MAX_LEASES; i++) {
		memset(dhcpd_state.leases[i].mac, 0xff, sizeof(dhcpd_state.leases[i].mac));
		dhcpd_state.leases[i].remaining = 65535;
		dhcpd_state.leases[i].state = DHCPD_LEASE_DECLINED;
	}
	memset(dhcpd_config.gateway, 0xff, sizeof(dhcpd_config.gateway));
	memset(dhcpd_config.dns, 0xff, sizeof(dhcpd_config.dns));
	dhcpd_config.lease_hi = 255;
	dhcpd_config.lease_lo = 255;
	{
		uint16_t emitted = 0;
		for (uint16_t offset = 0; offset < DHCPD_MAX_LEASES; offset += 32) {
			send_dhcpd(offset);
			CHECK(slen <= TCP_OUTBUF_SIZE,
			      "a paged DHCPD response fits the output buffer");
			emitted += count("\"mac\":");
			CHECK(balanced(), "each DHCPD lease page is valid JSON");
		}
		CHECK(emitted == DHCPD_MAX_LEASES,
		      "all 254 occupied leases are emitted across pages");
	}
}

int main(void)
{
	printf("== httpd/page_impl.c JSON tests ==\n");
	t_vlan();
	t_vlanlist();
	t_l2();
	t_l2_page();
	t_status_counters();
	t_status_macs();
	t_config();
	t_loop();
	t_dhcpd();
	printf("\n%d checks, %d failed\n", tests_run, tests_failed);
	return tests_failed ? 1 : 0;
}
