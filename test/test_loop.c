#include <stdint.h>
#include <stdio.h>
#include <string.h>

#include "rtl837x_common.h"
#include "rtl837x_loop.h"
#include "rtl837x_regs.h"
#include "rtl837x_sfr.h"
#include "rtl837x_stp.h"
#include "rtl837x_trap.h"
#include "hw_mock.h"
#include "timer.h"
#include "machine.h"
#include "uip.h"

#define CHECK(c, m) do { if (!(c)) { printf("FAIL: %s\n", (m)); return 1; } } while (0)

uint8_t rx_headers[16];
uint8_t uip_buf[UIP_CONF_BUFFER_ALLOC_SIZE];
struct uip_eth_addr uip_ethaddr = {{ 0x02, 0x11, 0x22, 0x33, 0x44, 0x55 }};
struct machine_runtime machine_detected = { 1, 0 };
volatile uint32_t ticks;
uint16_t uip_len;
uint16_t stp_loop_blocked;
bool stp_enabled;

static uint16_t links = 0x03ff;
static uint16_t tx_count;
static uint16_t last_tx_mask;
static uint8_t tx_frame[160];
static uint16_t blocked_calls;
static uint16_t clear_calls;
static uint16_t flush_calls;
static uint16_t fdb_updates;
static uint16_t last_fdb_pmask;
static uint32_t random_serial;
static uint8_t random_token[LOOP_TOKEN_LENGTH];
static uint16_t phy_admin_calls;
static bool phy_admin_enabled;
static uint8_t sfp_port;

uint16_t port_link_mask(void) { return links; }
enum sds_type port_to_sds_usage(uint8_t port)
{
	return port == sfp_port ? SDS_SFP : SDS_EPHY;
}
bool phy_admin_set(uint8_t port, bool enabled)
{
	(void)port;
	phy_admin_calls++;
	phy_admin_enabled = enabled;
	if (!enabled)
		hw_reg_set(RTL837X_RLDP_STATUS, 0);
	return true;
}
bool phy_admin_get(uint8_t port) { (void)port; return phy_admin_enabled; }
void delay(uint16_t ms) { (void)ms; }
void port_l2_forget_port(uint8_t port) { flush_calls++; (void)port; }
void print_phys_port(uint8_t port) { (void)port; }
void print_string(const char *s) { (void)s; }
void get_random_32(void)
{
	random_serial++;
	sfr_data[0] = 0xa5;
	sfr_data[1] = 0x5a;
	sfr_data[2] = random_serial >> 8;
	sfr_data[3] = random_serial;
	memcpy(random_token, sfr_data, sizeof(random_token));
}

int8_t vlan_get(uint16_t vid)
{
	(void)vid;
	sfr_data[0] = 0x02;
	return 0;
}
void port_l2mc_set(uint8_t mac_last, uint16_t vid, uint16_t pmask)
{
	(void)mac_last;
	(void)vid;
	fdb_updates++;
	last_fdb_pmask = pmask;
}
uint16_t port_pvid_get(uint8_t port) { (void)port; return 1; }

void stp_loop_block(uint8_t port, bool blocked)
{
	if (blocked) {
		stp_loop_blocked |= PORT_BIT(port);
		blocked_calls++;
	} else {
		stp_loop_blocked &= ~PORT_BIT(port);
		clear_calls++;
	}
}

void tcpip_output(void)
{
	struct {
		struct uip_eth_addr dst;
		struct uip_eth_addr src;
		struct rtl_tag tag;
		uint16_t ether_type;
		uint8_t payload[46];
	} *frame = (void *)&uip_buf[RTL_FRAME_DESC_SIZE];

	tx_count++;
	last_tx_mask = NTOHS(frame->tag.pmask);
	memcpy(tx_frame, frame, uip_len);
}

static void reset(void)
{
	hw_reset();
	ticks = 0;
	uip_len = 0;
	links = 0x03ff;
	tx_count = 0;
	last_tx_mask = 0;
	memset(tx_frame, 0, sizeof(tx_frame));
	memset(uip_buf, 0, sizeof(uip_buf));
	memset(rx_headers, 0, sizeof(rx_headers));
	blocked_calls = 0;
	clear_calls = 0;
	flush_calls = 0;
	fdb_updates = 0;
	last_fdb_pmask = 0;
	random_serial = 0;
	phy_admin_calls = 0;
	phy_admin_enabled = true;
	sfp_port = 0xff;
	stp_enabled = false;
	loop_init();
	loop_set_backend(LOOP_BACKEND_SOFTWARE);
	loop_set_enabled(true);
}

static void make_rx(uint8_t port, bool tagged)
{
	uint8_t body = TRAP_RX_HDR_SIZE;
	const uint8_t self[6] = { 0x02, 0x11, 0x22, 0x33, 0x44, 0x55 };

	memset(uip_buf, 0, sizeof(uip_buf));
	uip_buf[0] = 0x01; uip_buf[1] = 0x80; uip_buf[2] = 0xc2;
	uip_buf[3] = 0; uip_buf[4] = 0; uip_buf[5] = LOOP_MAC_LAST;
	memcpy(&uip_buf[6], self, sizeof(self));
	((struct rtl_tag *)&uip_buf[12])->tag = HTONS(RTL_FRAME_TAG_ID);
	if (tagged) {
		uip_buf[body++] = 0x81;
		uip_buf[body++] = 0x00;
		body += VLAN_TAG_SIZE - 2;
	}
	uip_buf[body++] = LOOP_ETHERTYPE >> 8;
	uip_buf[body++] = (uint8_t)LOOP_ETHERTYPE;
	uip_buf[body++] = LOOP_TX_MAGIC0;
	uip_buf[body++] = LOOP_TX_MAGIC1;
	uip_buf[body++] = LOOP_TX_MAGIC2;
	uip_buf[body++] = LOOP_TX_MAGIC3;
	uip_buf[body++] = LOOP_VERSION;
	uip_buf[body++] = 3;
	memcpy(&uip_buf[body], self, sizeof(self));
	body += sizeof(self);
	memcpy(&uip_buf[body], random_token, sizeof(random_token));
	uip_len = body + sizeof(random_token);
	rx_headers[3] = port;
}

int main(void)
{
	reset();
	CHECK(loop_probe_ports & PMASK_9, "RTL8373 starts with all user ports eligible");
	CHECK(fdb_updates && last_fdb_pmask == (PMASK_CPU | PMASK_9),
	      "enabling traps a copy to the CPU while retaining multicast forwarding");

	ticks = LOOP_INTERVAL_TICKS - 1;
	loop_tick();
	CHECK(tx_count == 0, "probes wait for the interval");
	ticks++;
	loop_tick();
	CHECK(tx_count == (MACHINE_MAX_PORT - MACHINE_MIN_PORT + 1),
	      "one probe is emitted per linked eligible port");
	CHECK((last_tx_mask & (last_tx_mask - 1)) == 0, "each TX tag targets exactly one port");
	CHECK(tx_frame[12] == (RTL_FRAME_TAG_ID >> 8), "the Realtek CPU tag remains distinct");
	CHECK(tx_frame[20] == (LOOP_ETHERTYPE >> 8) && tx_frame[21] == (uint8_t)LOOP_ETHERTYPE,
	      "the wire protocol uses the loop EtherType");
	CHECK(!memcmp(&tx_frame[34], random_token, LOOP_TOKEN_LENGTH),
	      "probes carry the current random token");

	reset();
	links = 0;
	ticks = LOOP_INTERVAL_TICKS;
	loop_tick();
	CHECK(tx_count == 0, "link-down ports do not send probes");
	links = PMASK_9;
	loop_blocked_ports = PORT_BIT(4);
	ticks += LOOP_INTERVAL_TICKS;
	loop_tick();
	CHECK(tx_count == 8, "blocked ports do not send probes");

	reset();
	make_rx(4, false);
	CHECK(loop_in() && loop_blocked_ports == PORT_BIT(4) && loop_detect_count == 1,
	      "a valid self probe blocks the receive port");
	CHECK(loop_last_tx_port == 3 && loop_last_rx_port == 4 && blocked_calls == 1 && flush_calls == 1,
	      "TX/RX diagnostics and ASIC flush/block actions are recorded");
	CHECK(!uip_len, "recognized probe frames are consumed");
	make_rx(4, false);
	loop_in();
	CHECK(loop_detect_count == 1 && blocked_calls == 1,
	      "a repeated probe while blocked does not count twice");
	CHECK(loop_clear_port(4) && !(loop_blocked_ports & PORT_BIT(4))
	      && clear_calls == 1 && !(stp_loop_blocked & PORT_BIT(4)),
	      "manual clear restores only the detected receive port");

	reset();
	make_rx(4, false);
	loop_in();
	CHECK(!loop_set_interval(0) && loop_interval_s == LOOP_DEFAULT_INTERVAL_S,
	      "interval zero is rejected without changing the setting");
	CHECK(loop_set_interval(3) && loop_interval_s == 3,
	      "Software interval accepts a different value");

	reset();
	make_rx(4, true);
	CHECK(loop_in() && loop_blocked_ports == PORT_BIT(4),
	      "VLAN-tagged trapped probes are parsed at the shifted offset");

	reset();
	make_rx(4, false);
	uip_buf[6] ^= 0x01;
	CHECK(loop_in() && !loop_blocked_ports, "a foreign source MAC is ignored");

	reset();
	make_rx(4, false);
	uip_buf[21] ^= 0x01;
	CHECK(!loop_in() && !loop_blocked_ports && uip_len,
	      "a foreign EtherType is left for normal RX dispatch");

	reset();
	make_rx(4, false);
	uip_buf[22] ^= 0x01;
	CHECK(loop_in() && !loop_blocked_ports, "a foreign payload magic is ignored");

	reset();
	make_rx(4, false);
	uip_buf[26] ^= 0x01;
	CHECK(loop_in() && !loop_blocked_ports, "an unsupported protocol version is ignored");

	reset();
	make_rx(4, false);
	uip_buf[28] ^= 0x01;
	CHECK(loop_in() && !loop_blocked_ports, "a foreign payload switch ID is ignored");

	reset();
	make_rx(4, false);
	uip_buf[34] ^= 0x01;
	CHECK(loop_in() && !loop_blocked_ports, "a forged fixed-value probe token is ignored");

	reset();
	make_rx(4, false);
	loop_set_enabled(false);
	loop_set_enabled(true);
	CHECK(loop_in() && !loop_blocked_ports,
	      "a token from before detection was re-enabled is ignored");

	reset();
	make_rx(4, false);
	uip_buf[27] = CPU_LOGICAL_PORT;
	CHECK(loop_in() && !loop_blocked_ports, "an invalid payload transmit port is ignored");

	reset();
	make_rx(4, false);
	uip_len--;
	CHECK(loop_in() && !loop_blocked_ports, "a truncated probe is ignored");

	reset();
	make_rx(4, true);
	uip_len = TRAP_RX_HDR_SIZE + 2;
	CHECK(loop_in() && !loop_blocked_ports && !uip_len,
	      "a tagged frame shorter than its EtherType is consumed safely");

	reset();
	make_rx(0x0f, false);
	CHECK(loop_in() && !loop_blocked_ports, "the CPU ingress port is rejected");

	reset();
	loop_set_enabled(false);
	ticks = LOOP_INTERVAL_TICKS;
	loop_tick();
	CHECK(!tx_count && fdb_updates && last_fdb_pmask == PMASK_9,
	      "disabled detection stops TX and restores multicast forwarding");

	hw_reset();
	ticks = 0;
	stp_enabled = false;
	loop_init();
	CHECK(loop_backend == LOOP_BACKEND_ASIC_RLDP,
	      "RTL8373 uses ASIC RLDP as the replacement backend");
	CHECK(loop_probe_ports == PMASK_9 && !loop_enabled && !loop_blocked_ports,
	      "ASIC initialization exposes all supported user ports");
	CHECK(loop_set_port(4, true), "all-port hardware probing can be confirmed");
	CHECK(loop_set_port(4, false) && !(loop_probe_ports & PORT_BIT(4))
	      && !(hw_reg_get(RTL837X_RLDP_TX_PORT_MASK) & PORT_BIT(4)),
	      "ASIC per-port disable updates the transmit port mask");
	CHECK(loop_set_port(4, true) && (loop_probe_ports & PORT_BIT(4)),
	      "ASIC per-port enable restores the transmit port mask");
	stp_enabled = true;
	CHECK(!loop_set_enabled(true), "ASIC RLDP and STP are mutually exclusive");
	stp_enabled = false;
	CHECK(loop_set_enabled(true), "ASIC RLDP enable succeeds after STP is disabled");
	CHECK(hw_reg_get(RTL837X_RLDP_CTRL)
	      == (BITU16(RLDP_ENABLE_BIT) | BITU16(RLPP_ENABLE_BIT)),
	      "RLDP and RLPP control bits are enabled");
	CHECK(hw_reg_get(RTL837X_RLDP_TIMER) == 0x07d007d0,
	      "the ASIC receives a 2-second interval in both timer fields");
	CHECK(hw_reg_get(RTL837X_RLDP_AUX) == RTL837X_RLDP_AUX_CFG,
	      "the pure-firmware auxiliary loop field is reproduced");
	CHECK((hw_reg_get(RTL837X_RLDP_TX_PORT_MASK) & PMASK_9) == PMASK_9,
	      "ASIC RLDP targets all enabled user ports");
	CHECK(loop_set_interval(5) && hw_reg_get(RTL837X_RLDP_TIMER) == 0x13881388,
	      "ASIC interval is programmed in both millisecond fields");
	CHECK(!loop_set_interval(66) && loop_interval_s == 5,
	      "ASIC intervals beyond the 16-bit millisecond fields are rejected");
	CHECK(hw_reg_get(RTL837X_RLDP_ID_HI) == 0x02112233,
	      "the first four switch MAC bytes are installed as the loop ID");
	CHECK(hw_reg_get(RTL837X_RLDP_ID_LO) == 0x00004455,
	      "the final two switch MAC bytes are installed without changing reserved bits");
	{
		const uint8_t changed_mac[MAC_ADDR_LEN] = {
			0x1c, 0x2a, 0xa3, 0x1a, 0x78, 0xe2
		};

		CHECK(loop_set_mac(changed_mac)
		      && hw_reg_get(RTL837X_RLDP_ID_HI) == 0x1c2aa31a
		      && hw_reg_get(RTL837X_RLDP_ID_LO) == 0x000078e2,
		      "runtime MAC changes refresh the ASIC RLDP identifier");
	}

	hw_reg_set(RTL837X_RLDP_STATUS, PORT_BIT(3) | PORT_BIT(4));
	ticks = SYS_TICK_HZ / 10;
	loop_tick();
	CHECK(loop_blocked_ports == (PORT_BIT(3) | PORT_BIT(4))
	      && loop_detect_count == 2 && loop_last_rx_port == 4,
	      "ASIC status transitions are counted once per newly blocked port");
	CHECK(blocked_calls == 2 && (stp_loop_blocked & (PORT_BIT(3) | PORT_BIT(4)))
	      == (PORT_BIT(3) | PORT_BIT(4)),
	      "ASIC loop transitions also enforce forwarding blocks");
	ticks += SYS_TICK_HZ / 10;
	loop_tick();
	CHECK(loop_detect_count == 2, "a stable ASIC bitmap is not counted again");
	CHECK(loop_clear_port(4) && !loop_blocked_ports && phy_admin_calls == 2,
	      "ASIC clear uses a link bounce and read-only 0x1090 readback");
	phy_admin_enabled = false;
	hw_reg_set(RTL837X_RLDP_STATUS, PORT_BIT(4));
	loop_tick();
	CHECK(!loop_clear_port(4) && phy_admin_enabled == false && phy_admin_calls == 2,
	      "ASIC clear does not enable an administratively disabled port");
	phy_admin_enabled = true;
	hw_reg_set(RTL837X_RLDP_STATUS, 0);
	ticks += SYS_TICK_HZ / 10;
	loop_tick();
	CHECK(!loop_blocked_ports, "link-driven ASIC status clearing is observed by polling");
	CHECK(!(stp_loop_blocked & (PORT_BIT(3) | PORT_BIT(4))),
	      "ASIC status clearing also restores forwarding blocks");
	CHECK(loop_set_enabled(false), "ASIC RLDP can be disabled");
	CHECK(!(hw_reg_get(RTL837X_RLDP_CTRL) & BITU16(RLDP_ENABLE_BIT))
	      && (hw_reg_get(RTL837X_RLDP_CTRL) & BITU16(RLPP_ENABLE_BIT)),
	      "disable clears detection while retaining RLPP state");
	CHECK(loop_set_backend(LOOP_BACKEND_SOFTWARE),
	      "backend fallback succeeds after the ASIC state is inactive and clear");

	loop_set_backend(LOOP_BACKEND_ASIC_RLDP);
	loop_set_enabled(true);
	sfp_port = 4;
	hw_reg_set(RTL837X_RLDP_STATUS, PORT_BIT(4));
	ticks += SYS_TICK_HZ / 10;
	loop_tick();
	CHECK(!loop_set_backend(LOOP_BACKEND_SOFTWARE)
	      && loop_backend == LOOP_BACKEND_ASIC_RLDP && loop_enabled
	      && (loop_blocked_ports & PORT_BIT(4))
	      && (hw_reg_get(RTL837X_RLDP_CTRL)
		  & (BITU16(RLDP_ENABLE_BIT) | BITU16(RLPP_ENABLE_BIT)))
		 == (BITU16(RLDP_ENABLE_BIT) | BITU16(RLPP_ENABLE_BIT)),
	      "a failed switch restores the enabled ASIC backend");
	sfp_port = 0xff;
	hw_reg_set(RTL837X_RLDP_STATUS, 0);
	ticks += SYS_TICK_HZ / 10;
	loop_tick();
	hw_reg_set(RTL837X_RLDP_STATUS, PORT_BIT(4));
	ticks += SYS_TICK_HZ / 10;
	loop_tick();
	CHECK(loop_set_backend(LOOP_BACKEND_SOFTWARE)
	      && loop_backend == LOOP_BACKEND_SOFTWARE && loop_enabled
	      && !loop_blocked_ports,
	      "backend switch preserves the enabled state on the new backend");
	loop_set_enabled(false);
	loop_set_port(4, false);
	CHECK(loop_set_backend(LOOP_BACKEND_ASIC_RLDP)
	      && !(loop_probe_ports & PORT_BIT(4))
	      && !(hw_reg_get(RTL837X_RLDP_TX_PORT_MASK) & PORT_BIT(4)),
	      "backend switch preserves explicit per-port probe masks");
	loop_set_backend(LOOP_BACKEND_SOFTWARE);
	CHECK(loop_set_interval(66), "Software interval accepts 66 seconds");
	CHECK(!loop_set_backend(LOOP_BACKEND_ASIC_RLDP)
	      && loop_backend == LOOP_BACKEND_SOFTWARE,
	      "backend switch rejects an interval outside the ASIC field range");

	machine_detected.isRTL8373 = 0;
	hw_reset();
	loop_init();
	CHECK(loop_backend == LOOP_BACKEND_ASIC_RLDP && loop_probe_ports == PMASK_6,
	      "RTL8372 also selects ASIC RLDP with its six-port mask");

	printf("loop tests passed\n");
	return 0;
}
