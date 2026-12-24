#include <stdint.h>
#include <stdio.h>

#include "rtl837x_common.h"
#include "rtl837x_loop.h"
#include "rtl837x_regs.h"
#include "rtl837x_sfr.h"
#include "rtl837x_stp.h"
#include "hw_mock.h"
#include "timer.h"
#include "machine.h"
#include "uip.h"

#define CHECK(c, m) do { if (!(c)) { printf("FAIL: %s\n", (m)); return 1; } } while (0)

struct uip_eth_addr uip_ethaddr = {{ 0x02, 0x11, 0x22, 0x33, 0x44, 0x55 }};
volatile uint32_t ticks;
uint16_t stp_loop_blocked;
bool stp_enabled;

static uint16_t blocked_calls;
static uint16_t clear_calls;
static uint16_t flush_calls;
static uint16_t phy_admin_calls;
static bool phy_admin_enabled;
static uint8_t sfp_port;
static uint16_t phy_admin_clear_mask;
static bool phy_admin_keep_loop_state;
static bool sds_link_enabled[2];
static uint16_t sds_link_off_calls[2];
static uint16_t sds_link_on_calls[2];
static uint8_t sds_link_fail_off[2];
static uint8_t sds_link_fail_on[2];
static uint16_t sds_link_clear_mask;
static bool sds_link_keep_loop_state;

int8_t phys_to_log_port(uint8_t phys_port)
{
#if MACHINE_CHIPSET == RTL8372
	static const int8_t physical_to_logical[] = { 4, 5, 6, 7, 3, 8 };
#elif MACHINE_CHIPSET == RTL8373 && defined(LOOP_TEST_PORT_COUNT) \
    && LOOP_TEST_PORT_COUNT == 8
	static const int8_t physical_to_logical[] = { 0, 1, 2, 3, 4, 5, 6, 7 };
#elif MACHINE_CHIPSET == RTL8373
	static const int8_t physical_to_logical[] = { 0, 1, 2, 3, 4, 5, 6, 7, 8 };
#else
	static const int8_t physical_to_logical[] = { 0, 1, 2, 3, 4, 5, 6, 7 };
#endif

	if (!phys_port || phys_port > sizeof(physical_to_logical))
		return -1;
	return physical_to_logical[phys_port - 1];
}

enum sds_type port_to_sds_usage(uint8_t port)
{
	return port == sfp_port ? SDS_SFP : SDS_EPHY;
}

int8_t port_to_sds(uint8_t port)
{
	if (port == MAC_SDS0)
		return 0;
	if (port == MAC_SDS1)
		return 1;
	return -1;
}

bool phy_admin_set(uint8_t port, bool enabled)
{
	(void)port;
	phy_admin_calls++;
	phy_admin_enabled = enabled;
	if (!enabled) {
		uint16_t state = hw_reg_get(RTL837X_RLDP_STATUS);
		uint16_t entered = hw_reg_get(RTL837X_RLDP_LOOPED_STATE);
		uint16_t left = hw_reg_get(RTL837X_RLDP_LEAVE_LOOP_STATE);

		hw_reg_set(RTL837X_RLDP_LOOPED_STATE,
		    entered & ~phy_admin_clear_mask);
		hw_reg_set(RTL837X_RLDP_LEAVE_LOOP_STATE,
		    left | phy_admin_clear_mask);
		if (!phy_admin_keep_loop_state)
			hw_reg_set(RTL837X_RLDP_STATUS,
			    state & ~phy_admin_clear_mask);
	}
	return true;
}

bool phy_admin_get(uint8_t port)
{
	(void)port;
	return phy_admin_enabled;
}

bool sds_link_set(uint8_t sds, bool enabled)
{
	uint16_t *calls;
	uint8_t *failures;

	if (sds > 1)
		return false;
	calls = enabled ? &sds_link_on_calls[sds] : &sds_link_off_calls[sds];
	failures = enabled ? &sds_link_fail_on[sds] : &sds_link_fail_off[sds];
	(*calls)++;
	if (*failures) {
		(*failures)--;
		return false;
	}
	sds_link_enabled[sds] = enabled;
	if (!enabled) {
		uint16_t state = hw_reg_get(RTL837X_RLDP_STATUS);
		uint16_t entered = hw_reg_get(RTL837X_RLDP_LOOPED_STATE);
		uint16_t left = hw_reg_get(RTL837X_RLDP_LEAVE_LOOP_STATE);

		hw_reg_set(RTL837X_RLDP_LOOPED_STATE,
		    entered & ~sds_link_clear_mask);
		hw_reg_set(RTL837X_RLDP_LEAVE_LOOP_STATE,
		    left | sds_link_clear_mask);
		if (!sds_link_keep_loop_state)
			hw_reg_set(RTL837X_RLDP_STATUS,
			    state & ~sds_link_clear_mask);
	}
	return true;
}

bool sds_link_get(uint8_t sds)
{
	return sds <= 1 && sds_link_enabled[sds];
}

void delay(uint16_t ms)
{
	(void)ms;
}

void port_l2_forget_port(uint8_t port)
{
	flush_calls++;
	(void)port;
}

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

static void reset(void)
{
	hw_reset();
	ticks = 0;
	blocked_calls = 0;
	clear_calls = 0;
	flush_calls = 0;
	phy_admin_calls = 0;
	phy_admin_enabled = true;
	sfp_port = 0xff;
	phy_admin_clear_mask = PMASK_9;
	phy_admin_keep_loop_state = false;
	sds_link_enabled[0] = true;
	sds_link_enabled[1] = true;
	sds_link_off_calls[0] = sds_link_off_calls[1] = 0;
	sds_link_on_calls[0] = sds_link_on_calls[1] = 0;
	sds_link_fail_off[0] = sds_link_fail_off[1] = 0;
	sds_link_fail_on[0] = sds_link_fail_on[1] = 0;
	sds_link_clear_mask = PMASK_9;
	sds_link_keep_loop_state = false;
	stp_enabled = false;
	loop_init();
}

#if MACHINE_CHIPSET != RTL8370 && (!defined(LOOP_TEST_PORT_COUNT) \
    || LOOP_TEST_PORT_COUNT != 8)
static void set_loop_state(uint16_t state)
{
	hw_reg_set(RTL837X_RLDP_STATUS, state);
	hw_reg_set(RTL837X_RLDP_LOOPED_STATE, state);
	hw_reg_set(RTL837X_RLDP_LEAVE_LOOP_STATE, 0);
}
#endif

#if MACHINE_CHIPSET == RTL8370
static int test_unavailable_asic(void)
{
	reset();
	CHECK(!loop_asic_available(), "the test target has no ASIC RLDP");
	CHECK(!loop_enabled && !loop_probe_ports && !loop_blocked_ports,
	      "unsupported ASIC state stays disabled without probes or blocks");
	CHECK(!loop_set_enabled(true), "ASIC enable is rejected when unavailable");
	CHECK(loop_set_enabled(false), "ASIC disable remains a no-op when unavailable");
	CHECK(!loop_set_port(0, true), "ASIC port configuration is unavailable");
	CHECK(!loop_set_port_mask((const uint8_t *)"11111111", 8),
	      "ASIC mask configuration is unavailable");
	CHECK(!loop_set_interval(2), "ASIC interval configuration is unavailable");
	CHECK(!loop_clear_port(MACHINE_MIN_PORT), "ASIC clear is unavailable");
	CHECK(loop_clear_all(), "clearing an empty unsupported ASIC succeeds");
	loop_tick();
	return 0;
}
#endif

#if MACHINE_CHIPSET == RTL8372
static int test_rtl8372(void)
{
	uint32_t original;
	unsigned long writes;

	reset();
	CHECK(loop_asic_available()
	      && loop_probe_ports == PMASK_6
	      && !loop_enabled,
	      "RTL8372 exposes its six-port ASIC mask");
	hw_reg_set(RTL837X_RLDP_TX_PORT_MASK, PMASK_6 | PMASK_CPU);
	original = hw_reg_get(RTL837X_RLDP_TX_PORT_MASK);
	writes = hw_writes;
	CHECK(!loop_set_port_mask((const uint8_t *)"11111", 5)
	      && hw_reg_get(RTL837X_RLDP_TX_PORT_MASK) == original
	      && hw_writes == writes,
	      "a six-port device rejects an aggregate mask of the wrong length");
	CHECK(!loop_set_port_mask((const uint8_t *)"00000x", 6)
	      && hw_reg_get(RTL837X_RLDP_TX_PORT_MASK) == original
	      && hw_writes == writes,
	      "an aggregate mask rejects characters other than zero and one");
	sfp_port = 8;
	CHECK(loop_set_port_mask((const uint8_t *)"000011", 6)
	      && (hw_reg_get(RTL837X_RLDP_TX_PORT_MASK) & PMASK_6)
		 == (PORT_BIT(3) | PORT_BIT(8))
	      && (hw_reg_get(RTL837X_RLDP_TX_PORT_MASK) & PMASK_CPU)
		 == PMASK_CPU
	      && loop_probe_ports == (PORT_BIT(3) | PORT_BIT(8)),
	      "physical port mask maps the two SFP positions on a scrambled six-port board");
	original = hw_reg_get(RTL837X_RLDP_TX_PORT_MASK);
	hw_reg_reject_write_bits(RTL837X_RLDP_TX_PORT_MASK, PORT_BIT(4));
	CHECK(!loop_set_port_mask((const uint8_t *)"100011", 6)
	      && hw_reg_get(RTL837X_RLDP_TX_PORT_MASK) == original
	      && loop_probe_ports == (PORT_BIT(3) | PORT_BIT(8)),
	      "failed aggregate readback restores the previous RTL8372 mask");
	hw_reg_reject_write_bits(RTL837X_RLDP_TX_PORT_MASK, 0);
	CHECK(loop_set_port_mask((const uint8_t *)"111111", 6)
	      && loop_probe_ports == PMASK_6,
	      "the six-port aggregate mask restores every physical port");

	sfp_port = MAC_SDS0;
	sds_link_clear_mask = PORT_BIT(MAC_SDS0);
	sds_link_keep_loop_state = true;
	set_loop_state(PORT_BIT(MAC_SDS0));
	ticks += SYS_TICK_HZ / 10;
	loop_tick();
	phy_admin_calls = 0;
	CHECK(loop_clear_port(MAC_SDS0)
	      && !loop_blocked_ports
	      && !phy_admin_calls
	      && sds_link_off_calls[0] == 1
	      && sds_link_on_calls[0] == 1
	      && sds_link_enabled[0]
	      && (hw_reg_get(RTL837X_RLDP_STATUS) & PORT_BIT(MAC_SDS0)),
	      "SDS0 SFP clear uses a SerDes link bounce on a six-port board");

	sfp_port = MAC_SDS1;
	sds_link_clear_mask = PORT_BIT(MAC_SDS1);
	set_loop_state(PORT_BIT(MAC_SDS1));
	ticks += SYS_TICK_HZ / 10;
	loop_tick();
	phy_admin_calls = 0;
	CHECK(loop_clear_port(MAC_SDS1)
	      && !loop_blocked_ports
	      && !phy_admin_calls
	      && sds_link_off_calls[1] == 1
	      && sds_link_on_calls[1] == 1
	      && sds_link_enabled[1]
	      && (hw_reg_get(RTL837X_RLDP_STATUS) & PORT_BIT(MAC_SDS1)),
	      "SDS1 SFP clear uses a SerDes link bounce on a six-port board");
	sfp_port = 0xff;
	CHECK(loop_set_enabled(true), "RTL8372 ASIC RLDP enables");
	return 0;
}
#endif

#if MACHINE_CHIPSET == RTL8373 && defined(LOOP_TEST_PORT_COUNT) \
    && LOOP_TEST_PORT_COUNT == 8
static int test_rtl8373_eight_port(void)
{
	uint32_t original;

	reset();
	hw_reg_set(RTL837X_RLDP_TX_PORT_MASK, PMASK_9 | PMASK_CPU);
	original = hw_reg_get(RTL837X_RLDP_TX_PORT_MASK);
	CHECK(!loop_set_port_mask((const uint8_t *)"000000000", 9)
	      && hw_reg_get(RTL837X_RLDP_TX_PORT_MASK) == original,
	      "an eight-port device rejects a nine-digit mask");
	CHECK(loop_set_port_mask((const uint8_t *)"00000001", 8)
	      && (hw_reg_get(RTL837X_RLDP_TX_PORT_MASK) & PMASK_9)
		 == PORT_BIT(7)
	      && (hw_reg_get(RTL837X_RLDP_TX_PORT_MASK) & PMASK_CPU)
		 == PMASK_CPU
	      && loop_probe_ports == PORT_BIT(7),
	      "an eight-port mask clears the unused ninth ASIC port");
	return 0;
}
#endif

#if MACHINE_CHIPSET == RTL8373 && (!defined(LOOP_TEST_PORT_COUNT) \
    || LOOP_TEST_PORT_COUNT != 8)
static int test_rtl8373(void)
{
	reset();
	CHECK(loop_asic_available()
	      && loop_probe_ports == PMASK_9
	      && !loop_enabled
	      && !loop_blocked_ports,
	      "RTL8373 initialization exposes all supported user ports");
	CHECK(loop_set_port(4, true), "all-port hardware probing can be confirmed");
	CHECK(loop_set_port(4, false)
	      && !(loop_probe_ports & PORT_BIT(4))
	      && !(hw_reg_get(RTL837X_RLDP_TX_PORT_MASK) & PORT_BIT(4)),
	      "ASIC per-port disable updates the transmit port mask");
	CHECK(loop_set_port(4, true)
	      && (loop_probe_ports & PORT_BIT(4)),
	      "ASIC per-port enable restores the transmit port mask");
	{
		uint32_t original;
		unsigned long writes;

		hw_reg_set(RTL837X_RLDP_TX_PORT_MASK,
		    hw_reg_get(RTL837X_RLDP_TX_PORT_MASK) | PMASK_CPU);
		original = hw_reg_get(RTL837X_RLDP_TX_PORT_MASK);
		writes = hw_writes;
		CHECK(!loop_set_port_mask((const uint8_t *)"11111111", 8)
		      && hw_reg_get(RTL837X_RLDP_TX_PORT_MASK) == original
		      && hw_writes == writes,
		      "a nine-port device rejects an eight-digit aggregate mask");
		CHECK(!loop_set_port_mask((const uint8_t *)"01110111x", 9)
		      && hw_reg_get(RTL837X_RLDP_TX_PORT_MASK) == original
		      && hw_writes == writes,
		      "a nine-port aggregate mask rejects a non-binary character");
		sfp_port = 8;
		CHECK(loop_set_port_mask((const uint8_t *)"011101110", 9)
		      && loop_probe_ports
			 == (PORT_BIT(1) | PORT_BIT(2) | PORT_BIT(3)
			  | PORT_BIT(5) | PORT_BIT(6) | PORT_BIT(7)),
		      "a leading-zero mask follows physical order and clears the SFP port");
		CHECK((hw_reg_get(RTL837X_RLDP_TX_PORT_MASK) & PMASK_CPU)
		      == PMASK_CPU,
		      "the nine-port aggregate preserves the CPU-port bit");
		original = hw_reg_get(RTL837X_RLDP_TX_PORT_MASK);
		hw_reg_reject_write_bits(RTL837X_RLDP_TX_PORT_MASK, PORT_BIT(0));
		CHECK(!loop_set_port_mask((const uint8_t *)"111101110", 9)
		      && hw_reg_get(RTL837X_RLDP_TX_PORT_MASK) == original
		      && loop_probe_ports
			 == (PORT_BIT(1) | PORT_BIT(2) | PORT_BIT(3)
			  | PORT_BIT(5) | PORT_BIT(6) | PORT_BIT(7)),
		      "failed aggregate readback restores the previous RTL8373 mask");
		hw_reg_reject_write_bits(RTL837X_RLDP_TX_PORT_MASK, 0);
		CHECK(loop_set_port_mask((const uint8_t *)"111111111", 9)
		      && loop_probe_ports == PMASK_9,
		      "the nine-port aggregate mask restores every physical port");
	}
	stp_enabled = true;
	CHECK(!loop_set_enabled(true), "ASIC RLDP and STP are mutually exclusive");
	stp_enabled = false;
	CHECK(loop_set_enabled(true), "ASIC RLDP enables after STP is disabled");
	CHECK(hw_reg_get(RTL837X_RLDP_CTRL)
	      == (BITU16(RLDP_ENABLE_BIT) | BITU16(RLDP_MODE_BIT)),
	      "RLDP enable and periodic-trigger mode bits are enabled");
	CHECK(hw_reg_get(RTL837X_RLDP_TIMER) == 0x07d007d0,
	      "the ASIC receives a 2-second interval in both timer fields");
	CHECK(hw_reg_get(RTL837X_RLDP_AUX) == RTL837X_RLDP_AUX_CFG,
	      "the retry/check configuration is installed");
	CHECK((hw_reg_get(RTL837X_RLDP_TX_PORT_MASK) & PMASK_9) == PMASK_9,
	      "ASIC RLDP targets all enabled user ports");
	CHECK(loop_set_interval(5)
	      && hw_reg_get(RTL837X_RLDP_TIMER) == 0x13881388,
	      "ASIC interval is programmed in both millisecond fields");
	CHECK(!loop_set_interval(66) && loop_interval_s == 5,
	      "ASIC intervals beyond the 16-bit millisecond fields are rejected");
	CHECK(hw_reg_get(RTL837X_RLDP_ID_HI) == 0x02112233,
	      "the first four switch MAC bytes are installed as the loop ID");
	CHECK(hw_reg_get(RTL837X_RLDP_ID_LO) == 0x00004455,
	      "the final two switch MAC bytes preserve reserved bits");
	{
		const uint8_t changed_mac[MAC_ADDR_LEN] = {
			0x1c, 0x2a, 0xa3, 0x1a, 0x78, 0xe2
		};

		CHECK(loop_set_mac(changed_mac)
		      && hw_reg_get(RTL837X_RLDP_ID_HI) == 0x1c2aa31a
		      && hw_reg_get(RTL837X_RLDP_ID_LO) == 0x000078e2,
		      "runtime MAC changes refresh the ASIC RLDP identifier");
	}

	hw_reg_set(RTL837X_RLDP_LOOPED_STATE, PORT_BIT(4));
	hw_reg_set(RTL837X_RLDP_STATUS, 0);
	ticks += SYS_TICK_HZ / 10;
	loop_tick();
	CHECK(loop_blocked_ports == PORT_BIT(4) && loop_detect_count == 1,
	      "a fresh LOOPED_STATE entry overrides an earlier leave state");
	hw_reg_set(RTL837X_RLDP_LOOPED_STATE, 0);
	ticks += SYS_TICK_HZ / 10;
	loop_tick();
	CHECK(!loop_blocked_ports,
	      "a cleared LOOPED_STATE entry updates the software block");
	loop_detect_count = 0;
	loop_last_rx_port = 0xff;
	blocked_calls = 0;
	clear_calls = 0;
	flush_calls = 0;

	hw_reg_set(RTL837X_RLDP_STATUS, PORT_BIT(CPU_LOGICAL_PORT));
	ticks += SYS_TICK_HZ / 10;
	loop_tick();
	CHECK(!loop_blocked_ports && !loop_detect_count,
	      "ASIC status ignores the CPU and other non-user ports");

	CHECK(loop_set_enabled(false)
	      && !(hw_reg_get(RTL837X_RLDP_CTRL)
		  & (BITU16(RLDP_ENABLE_BIT) | BITU16(RLDP_MODE_BIT))),
	      "ASIC disable clears enable and trigger-mode state");
	hw_reg_reject_write_bits(RTL837X_RLDP_CTRL,
	    BITU16(RLDP_MODE_BIT));
	CHECK(!loop_set_enabled(true) && !loop_enabled
	      && !(hw_reg_get(RTL837X_RLDP_CTRL)
		  & (BITU16(RLDP_ENABLE_BIT) | BITU16(RLDP_MODE_BIT))),
	      "failed trigger-mode write cannot leave RLDP enabled");
	hw_reg_reject_write_bits(RTL837X_RLDP_CTRL, 0);
	hw_reg_reject_write_bits(RTL837X_RLDP_CTRL,
	    BITU16(RLDP_ENABLE_BIT));
	CHECK(!loop_set_enabled(true) && !loop_enabled
	      && !(hw_reg_get(RTL837X_RLDP_CTRL)
		  & (BITU16(RLDP_ENABLE_BIT) | BITU16(RLDP_MODE_BIT))),
	      "failed RLDP-enable write rolls all control state back");
	hw_reg_reject_write_bits(RTL837X_RLDP_CTRL, 0);
	CHECK(loop_set_enabled(true), "ASIC enable succeeds after injected failures");

	set_loop_state(PORT_BIT(3) | PORT_BIT(4));
	ticks += SYS_TICK_HZ / 10;
	loop_tick();
	CHECK(loop_blocked_ports == (PORT_BIT(3) | PORT_BIT(4))
	      && loop_detect_count == 2 && loop_last_rx_port == 4,
	      "ASIC status transitions are counted once per newly blocked port");
	CHECK(blocked_calls == 2 && (stp_loop_blocked
	      & (PORT_BIT(3) | PORT_BIT(4)))
	      == (PORT_BIT(3) | PORT_BIT(4)),
	      "ASIC loop transitions enforce forwarding blocks");
	ticks += SYS_TICK_HZ / 10;
	loop_tick();
	CHECK(loop_detect_count == 2, "a stable ASIC bitmap is not counted again");
	phy_admin_keep_loop_state = true;
	CHECK(loop_clear_port(4) && !loop_blocked_ports
	      && phy_admin_calls == 2
	      && (hw_reg_get(RTL837X_RLDP_STATUS)
		  & (PORT_BIT(3) | PORT_BIT(4)))
		 == (PORT_BIT(3) | PORT_BIT(4)),
	      "ASIC clear honors LEAVE_LOOP_STATE when LOOP_STATE stays latched");

	phy_admin_enabled = false;
	phy_admin_keep_loop_state = false;
	set_loop_state(PORT_BIT(4));
	ticks += SYS_TICK_HZ / 10;
	loop_tick();
	phy_admin_calls = 0;
	CHECK(!loop_clear_port(4) && !phy_admin_enabled && !phy_admin_calls,
	      "ASIC clear preserves an administratively disabled port");
	phy_admin_enabled = true;

	set_loop_state(0);
	ticks += SYS_TICK_HZ / 10;
	loop_tick();
	CHECK(!loop_blocked_ports
	      && !(stp_loop_blocked & (PORT_BIT(3) | PORT_BIT(4))),
	      "link-driven ASIC status clearing restores forwarding blocks");

	sfp_port = 0xff;
	set_loop_state(0);
	ticks += SYS_TICK_HZ / 10;
	loop_tick();

	sfp_port = MAC_SDS1;
	sds_link_clear_mask = PORT_BIT(MAC_SDS1);
	sds_link_keep_loop_state = true;
	set_loop_state(PORT_BIT(MAC_SDS1));
	ticks += SYS_TICK_HZ / 10;
	loop_tick();
	phy_admin_calls = 0;
	sds_link_off_calls[1] = sds_link_on_calls[1] = 0;
	CHECK(loop_clear_port(MAC_SDS1)
	      && !loop_blocked_ports
	      && !phy_admin_calls
	      && sds_link_off_calls[1] == 1
	      && sds_link_on_calls[1] == 1
	      && sds_link_enabled[1]
	      && (hw_reg_get(RTL837X_RLDP_STATUS) & PORT_BIT(MAC_SDS1)),
	      "SFP clear honors LEAVE_LOOP_STATE with a latched LOOP_STATE");

	set_loop_state(PORT_BIT(MAC_SDS1));
	ticks += SYS_TICK_HZ / 10;
	loop_tick();
	sds_link_off_calls[1] = sds_link_on_calls[1] = 0;
	sds_link_fail_off[1] = 1;
	CHECK(!loop_clear_port(MAC_SDS1)
	      && (loop_blocked_ports & PORT_BIT(MAC_SDS1))
	      && sds_link_off_calls[1] == 1
	      && sds_link_on_calls[1] == 1
	      && sds_link_enabled[1],
	      "SFP clear restores the SerDes after an OFF readback failure");

	sds_link_enabled[1] = false;
	set_loop_state(PORT_BIT(MAC_SDS1));
	ticks += SYS_TICK_HZ / 10;
	loop_tick();
	sds_link_off_calls[1] = sds_link_on_calls[1] = 0;
	CHECK(!loop_clear_port(MAC_SDS1)
	      && !sds_link_enabled[1]
	      && !sds_link_off_calls[1]
	      && !sds_link_on_calls[1],
	      "SFP clear preserves an administratively disabled SerDes");
	sds_link_enabled[1] = true;

	set_loop_state(PORT_BIT(MAC_SDS1));
	ticks += SYS_TICK_HZ / 10;
	loop_tick();
	sds_link_off_calls[1] = sds_link_on_calls[1] = 0;
	sds_link_fail_on[1] = 2;
	CHECK(!loop_clear_port(MAC_SDS1)
	      && !loop_blocked_ports
	      && sds_link_off_calls[1] == 1
	      && sds_link_on_calls[1] == 2
	      && !sds_link_enabled[1],
	      "SFP clear reports SerDes restoration failure after clearing loop state");
	sds_link_enabled[1] = true;
	sds_link_fail_on[1] = 0;

	sds_link_keep_loop_state = true;
	phy_admin_keep_loop_state = true;
	phy_admin_clear_mask = PORT_BIT(3);
	sds_link_clear_mask = PORT_BIT(MAC_SDS1);
	set_loop_state(PORT_BIT(3) | PORT_BIT(MAC_SDS1));
	ticks += SYS_TICK_HZ / 10;
	loop_tick();
	phy_admin_calls = 0;
	sds_link_enabled[1] = false;
	sds_link_off_calls[1] = sds_link_on_calls[1] = 0;
	CHECK(!loop_clear_all()
	      && loop_blocked_ports == (PORT_BIT(3) | PORT_BIT(MAC_SDS1))
	      && (stp_loop_blocked & (PORT_BIT(3) | PORT_BIT(MAC_SDS1)))
		 == (PORT_BIT(3) | PORT_BIT(MAC_SDS1))
	      && (hw_reg_get(RTL837X_RLDP_STATUS)
		  & (PORT_BIT(3) | PORT_BIT(MAC_SDS1)))
		 == (PORT_BIT(3) | PORT_BIT(MAC_SDS1))
	      && !phy_admin_calls
	      && !sds_link_off_calls[1]
	      && !sds_link_on_calls[1],
	      "clear-all preflights SFP and copper blocks before link churn");
	sds_link_enabled[1] = true;
	phy_admin_calls = 0;
	sds_link_off_calls[1] = sds_link_on_calls[1] = 0;
	CHECK(loop_clear_all()
	      && !loop_blocked_ports
	      && phy_admin_calls == 2
	      && sds_link_off_calls[1] == 1
	      && sds_link_on_calls[1] == 1
	      && sds_link_enabled[1],
	      "clear-all bounces copper and SFP links in one operation");

	phy_admin_clear_mask = PMASK_9;
	phy_admin_keep_loop_state = false;
	sds_link_clear_mask = PMASK_9;
	sds_link_keep_loop_state = false;
	sfp_port = 0xff;
	set_loop_state(0);
	ticks += SYS_TICK_HZ / 10;
	loop_tick();
	CHECK(loop_set_enabled(false)
	      && !(hw_reg_get(RTL837X_RLDP_CTRL)
		  & (BITU16(RLDP_ENABLE_BIT) | BITU16(RLDP_MODE_BIT))),
	      "ASIC RLDP can be disabled without a software fallback");
	return 0;
}
#endif

int main(void)
{
#if MACHINE_CHIPSET == RTL8373 && defined(LOOP_TEST_PORT_COUNT) \
    && LOOP_TEST_PORT_COUNT == 8
	int ret = test_rtl8373_eight_port();
#elif MACHINE_CHIPSET == RTL8373
	int ret = test_rtl8373();
#elif MACHINE_CHIPSET == RTL8372
	int ret = test_rtl8372();
#elif MACHINE_CHIPSET == RTL8370
	int ret = test_unavailable_asic();
#else
#error Unsupported test chipset
#endif
	if (ret)
		return ret;
	printf("loop tests passed\n");
	return 0;
}
