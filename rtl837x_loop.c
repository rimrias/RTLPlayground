#pragma codeseg BANK4
#pragma constseg BANK4

#include "rtl837x_common.h"
#include "rtl837x_loop.h"
#include "rtl837x_phy.h"
#include "rtl837x_port.h"
#include "rtl837x_regs.h"
#include "rtl837x_serdes.h"
#include "rtl837x_sfr.h"
#include "rtl837x_stp.h"
#include "machine.h"
#include "timer.h"
#include "uip.h"

extern __xdata uint8_t sfr_data[4];
extern __xdata struct uip_eth_addr uip_ethaddr;

#define LOOP_ASIC_POLL_TICKS	(SYS_TICK_HZ / 10)
#define LOOP_ASIC_CTRL_CONFIG_MASK \
	(((uint32_t)1 << RLDP_ENABLE_BIT) \
	 | ((uint32_t)1 << RLDP_COMPARE_ID_BIT) \
	 | ((uint32_t)1 << RLDP_MODE_BIT))
#define LOOP_ASIC_CTRL_ACTIVE \
	((uint32_t)1 << RLDP_MODE_BIT)

static __xdata struct timer loop_timer;
__xdata bool loop_enabled;
__xdata uint16_t loop_probe_ports;
__xdata uint16_t loop_blocked_ports;
__xdata uint16_t loop_detect_count;
__xdata uint8_t loop_last_rx_port;
static __xdata uint16_t loop_asic_status;
static __xdata uint16_t loop_asic_current;
static __xdata uint16_t loop_asic_entered;
static __xdata uint16_t loop_asic_left;
static __xdata uint32_t loop_port_mask_work;
static __xdata uint32_t loop_port_mask_before;
static __xdata uint32_t loop_port_mask_after;
static __xdata uint16_t loop_clear_before;
static __xdata bool loop_clear_admin_enabled;
__xdata uint16_t loop_interval_s;

static uint32_t loop_interval_ms(void) __reentrant
{
	return (uint32_t)loop_interval_s * 1000UL;
}

static bool loop_port_valid(uint8_t port) __reentrant
{
	return MACHINE_PORT_VALID(port);
}

static uint32_t loop_reg_get(uint16_t reg) __reentrant
{
	reg_read(reg);
	return ((uint32_t)SFR_DATA_24 << 24)
	    | ((uint32_t)SFR_DATA_16 << 16)
	    | ((uint32_t)SFR_DATA_8 << 8)
	    | SFR_DATA_0;
}

static void loop_reg_set(uint16_t reg, uint32_t value) __reentrant
{
	REG_SET(reg, value);
}

static uint16_t loop_user_port_mask(void) __reentrant;
static bool loop_clear_all_ready(void) __reentrant;
static bool loop_port_admin_get(uint8_t port) __reentrant;
static bool loop_port_admin_set(uint8_t port, bool enabled) __reentrant;

static bool loop_asic_set_id(const __xdata uint8_t *mac) __reentrant
{
	static __xdata uint32_t id_hi;
	static __xdata uint32_t id_lo;

	id_hi = ((uint32_t)mac[0] << 24)
	    | ((uint32_t)mac[1] << 16)
	    | ((uint32_t)mac[2] << 8)
	    | mac[3];
	loop_reg_set(RTL837X_RLDP_ID_HI, id_hi);
	id_lo = loop_reg_get(RTL837X_RLDP_ID_LO);
	id_lo = (id_lo & 0xffff0000UL)
	    | ((uint32_t)mac[4] << 8)
	    | mac[5];
	loop_reg_set(RTL837X_RLDP_ID_LO, id_lo);
	return loop_reg_get(RTL837X_RLDP_ID_HI) == id_hi
	    && loop_reg_get(RTL837X_RLDP_ID_LO) == id_lo;
}

static uint16_t loop_asic_poll(void) __reentrant
{
	uint16_t status;
	uint16_t added;
	uint16_t removed;

	loop_asic_current = (uint16_t)loop_reg_get(RTL837X_RLDP_STATUS);
	loop_asic_entered = (uint16_t)loop_reg_get(RTL837X_RLDP_LOOPED_STATE);
	loop_asic_left = (uint16_t)loop_reg_get(RTL837X_RLDP_LEAVE_LOOP_STATE);
	/* LOOP_STATE may stay latched after LEAVE_LOOP_STATE reports recovery. */
	status = (loop_asic_entered | (loop_asic_current & ~loop_asic_left))
	    & loop_user_port_mask();
	added = status & ~loop_asic_status;
	removed = loop_asic_status & ~status;
	loop_blocked_ports = status;
	for (uint8_t port = MACHINE_MIN_PORT; port <= MACHINE_MAX_PORT; port++) {
		if (added & PORT_BIT(port)) {
			loop_detect_count++;
			loop_last_rx_port = port;
			port_l2_forget_port(port);
			stp_loop_block(port, true);
		} else if (removed & PORT_BIT(port)) {
			stp_loop_block(port, false);
		}
	}
	loop_asic_status = status;
	return status;
}

static uint16_t loop_user_port_mask(void) __reentrant
{
	return (uint16_t)(((uint32_t)1 << (MACHINE_MAX_PORT + 1))
	    - ((uint32_t)1 << MACHINE_MIN_PORT));
}

static uint8_t loop_phys_port_count(void) __reentrant
{
	uint8_t count = 0;

	for (uint8_t physical = 1; physical <= 9; physical++) {
		if ((int8_t)phys_to_log_port(physical) >= 0)
			count++;
	}
	return count;
}

void loop_init(void) __banked
{
	loop_blocked_ports = 0;
	stp_loop_blocked = 0;
	loop_probe_ports = 0;
	loop_detect_count = 0;
	loop_last_rx_port = 0xff;
	loop_asic_status = 0;
	loop_interval_s = LOOP_DEFAULT_INTERVAL_S;
	loop_enabled = false;
	if (!loop_asic_available())
		return;
	loop_enabled = !!(loop_reg_get(RTL837X_RLDP_CTRL)
	    & BITU16(RLDP_ENABLE_BIT));
	loop_probe_ports = (uint16_t)loop_reg_get(RTL837X_RLDP_TX_PORT_MASK)
	    & loop_user_port_mask();
	if (!loop_probe_ports && !loop_enabled) {
		loop_probe_ports = loop_user_port_mask();
		loop_reg_set(RTL837X_RLDP_TX_PORT_MASK, loop_probe_ports);
	}
	loop_asic_poll();
	timer_set(&loop_timer, LOOP_ASIC_POLL_TICKS);
}

bool loop_asic_available(void) __banked
{
	return SOC_FAMILY == RTL837X;
}

bool loop_set_enabled(bool enabled) __banked __reentrant
{
	static __xdata uint32_t ctrl;
	static __xdata uint32_t original_ctrl;
	static __xdata uint32_t wanted_ctrl;

	if (!loop_asic_available())
		return !enabled;
	if (enabled && stp_enabled)
		return false;
	original_ctrl = loop_reg_get(RTL837X_RLDP_CTRL);
	if (enabled) {
		if (!loop_asic_set_id(uip_ethaddr.addr))
			return false;
		loop_reg_set(RTL837X_RLDP_TIMER,
		    (loop_interval_ms() << 16) | loop_interval_ms());
		loop_reg_set(RTL837X_RLDP_AUX, RTL837X_RLDP_AUX_CFG);
		loop_reg_set(RTL837X_RLDP_TX_PORT_MASK,
		    (loop_reg_get(RTL837X_RLDP_TX_PORT_MASK)
			& ~((uint32_t)loop_user_port_mask()))
		    | loop_probe_ports);
		if (loop_reg_get(RTL837X_RLDP_TIMER)
			!= ((loop_interval_ms() << 16) | loop_interval_ms())
		    || loop_reg_get(RTL837X_RLDP_AUX)
			!= RTL837X_RLDP_AUX_CFG
		    || ((loop_reg_get(RTL837X_RLDP_TX_PORT_MASK)
			& loop_user_port_mask()) != loop_probe_ports))
			return false;

		wanted_ctrl = (original_ctrl
		    & ~LOOP_ASIC_CTRL_CONFIG_MASK)
		    | LOOP_ASIC_CTRL_ACTIVE;
		loop_reg_set(RTL837X_RLDP_CTRL, wanted_ctrl);
		ctrl = loop_reg_get(RTL837X_RLDP_CTRL);
		if ((ctrl & LOOP_ASIC_CTRL_CONFIG_MASK)
		    != LOOP_ASIC_CTRL_ACTIVE) {
			loop_reg_set(RTL837X_RLDP_CTRL, original_ctrl);
			return false;
		}

		loop_reg_set(RTL837X_RLDP_CTRL,
		    wanted_ctrl | ((uint32_t)1 << RLDP_ENABLE_BIT));
		ctrl = loop_reg_get(RTL837X_RLDP_CTRL);
		if ((ctrl & LOOP_ASIC_CTRL_CONFIG_MASK)
		    != (LOOP_ASIC_CTRL_ACTIVE
			| ((uint32_t)1 << RLDP_ENABLE_BIT))) {
			loop_reg_set(RTL837X_RLDP_CTRL, original_ctrl);
			loop_enabled = !!(loop_reg_get(RTL837X_RLDP_CTRL)
			    & BITU16(RLDP_ENABLE_BIT));
			loop_asic_poll();
			timer_restart(&loop_timer);
			return false;
		}
	} else {
		wanted_ctrl = original_ctrl & ~LOOP_ASIC_CTRL_CONFIG_MASK;
		loop_reg_set(RTL837X_RLDP_CTRL, wanted_ctrl);
		if (loop_reg_get(RTL837X_RLDP_CTRL)
		    & LOOP_ASIC_CTRL_CONFIG_MASK) {
			loop_reg_set(RTL837X_RLDP_CTRL, original_ctrl);
			loop_enabled = !!(loop_reg_get(RTL837X_RLDP_CTRL)
			    & BITU16(RLDP_ENABLE_BIT));
			loop_asic_poll();
			timer_restart(&loop_timer);
			return false;
		}
	}
	loop_enabled = !!(loop_reg_get(RTL837X_RLDP_CTRL)
	    & BITU16(RLDP_ENABLE_BIT));
	loop_asic_poll();
	timer_restart(&loop_timer);
	return loop_enabled == enabled;
}

bool loop_set_interval(uint16_t seconds) __banked __reentrant
{
	static __xdata uint32_t value;

	if (!loop_asic_available()
	    || seconds < LOOP_MIN_INTERVAL_S
	    || seconds > LOOP_MAX_INTERVAL_S)
		return false;
	value = (uint32_t)seconds * 1000UL;
	loop_reg_set(RTL837X_RLDP_TIMER, (value << 16) | value);
	if (loop_reg_get(RTL837X_RLDP_TIMER)
	    != ((value << 16) | value))
		return false;
	loop_interval_s = seconds;
	return true;
}

bool loop_set_mac(const __xdata uint8_t *mac) __banked
{
	return !loop_asic_available() || loop_asic_set_id(mac);
}

bool loop_set_port(uint8_t port, bool enabled) __banked __reentrant
{
	if (!loop_asic_available() || !loop_port_valid(port))
		return false;
	loop_port_mask_work = loop_reg_get(RTL837X_RLDP_TX_PORT_MASK);
	if (enabled)
		loop_port_mask_work |= PORT_BIT(port);
	else
		loop_port_mask_work &= ~((uint32_t)PORT_BIT(port));
	loop_reg_set(RTL837X_RLDP_TX_PORT_MASK, loop_port_mask_work);
	loop_port_mask_work = loop_reg_get(RTL837X_RLDP_TX_PORT_MASK);
	loop_probe_ports = (uint16_t)loop_port_mask_work
	    & loop_user_port_mask();
	return !!(loop_port_mask_work & PORT_BIT(port)) == enabled;
}

bool loop_set_port_mask(const __xdata uint8_t *mask, uint8_t length) __banked
{
	uint16_t user_mask;
	uint8_t physical;
	int8_t port;

	if (!loop_asic_available() || length != loop_phys_port_count())
		return false;
	for (physical = 1; physical <= length; physical++) {
		if (mask[physical - 1] != '0' && mask[physical - 1] != '1')
			return false;
		if ((int8_t)phys_to_log_port(physical) < 0)
			return false;
	}

	user_mask = loop_user_port_mask();
	loop_port_mask_before = loop_reg_get(RTL837X_RLDP_TX_PORT_MASK);
	loop_port_mask_work = loop_port_mask_before
	    & ~((uint32_t)user_mask);
	for (physical = 1; physical <= length; physical++) {
		if (mask[physical - 1] == '0')
			continue;
		port = phys_to_log_port(physical);
		loop_port_mask_work |= PORT_BIT(port);
	}
	loop_reg_set(RTL837X_RLDP_TX_PORT_MASK, loop_port_mask_work);
	loop_port_mask_after = loop_reg_get(RTL837X_RLDP_TX_PORT_MASK);
	loop_probe_ports = (uint16_t)loop_port_mask_after
	    & user_mask;
	if ((loop_port_mask_after & user_mask)
	    != (loop_port_mask_work & user_mask)) {
		loop_reg_set(RTL837X_RLDP_TX_PORT_MASK, loop_port_mask_before);
		loop_port_mask_after = loop_reg_get(RTL837X_RLDP_TX_PORT_MASK);
		loop_probe_ports = (uint16_t)loop_port_mask_after
		    & user_mask;
		return false;
	}
	return true;
}

void loop_tick(void) __banked
{
	if (!loop_asic_available())
		return;
	if (timer_expired(&loop_timer)) {
		timer_reset(&loop_timer);
		loop_asic_poll();
	}
}

static bool loop_port_admin_get(uint8_t port) __reentrant
{
	int8_t sds;

	if (port_to_sds_usage(port) != SDS_SFP)
		return phy_admin_get(port);
	sds = port_to_sds(port);
	return sds >= 0 && sds_link_get((uint8_t)sds);
}

static bool loop_port_admin_set(uint8_t port, bool enabled) __reentrant
{
	int8_t sds;

	if (port_to_sds_usage(port) != SDS_SFP)
		return phy_admin_set(port, enabled);
	sds = port_to_sds(port);
	return sds >= 0 && sds_link_set((uint8_t)sds, enabled);
}

bool loop_clear_port(uint8_t port) __banked
{
	uint16_t bit;

	if (!loop_asic_available() || !loop_port_valid(port))
		return false;
	loop_asic_poll();
	bit = PORT_BIT(port);
	if (!(loop_blocked_ports & bit))
		return true;
	loop_clear_admin_enabled = loop_port_admin_get(port);
	if (!loop_clear_admin_enabled)
		return false;
	loop_clear_before = loop_blocked_ports;
	if (!loop_port_admin_set(port, false)) {
		if (!loop_port_admin_set(port, true))
			loop_port_admin_set(port, true);
		return false;
	}
	delay(100);
	loop_asic_poll();
	if (loop_blocked_ports & bit) {
		if (!loop_port_admin_set(port, true))
			loop_port_admin_set(port, true);
		return false;
	}
	if (loop_blocked_ports & ~loop_clear_before) {
		if (!loop_port_admin_set(port, true))
			loop_port_admin_set(port, true);
		return false;
	}
	return loop_port_admin_set(port, true)
	    || loop_port_admin_set(port, true);
}

static bool loop_clear_all_ready(void) __reentrant
{
	for (uint8_t port = MACHINE_MIN_PORT; port <= MACHINE_MAX_PORT; port++) {
		if (!(loop_blocked_ports & PORT_BIT(port)))
			continue;
		if (!loop_port_admin_get(port))
			return false;
	}
	return true;
}

bool loop_clear_all(void) __banked
{
	uint16_t blocked;

	if (!loop_asic_available())
		return !loop_blocked_ports;
	loop_asic_poll();
	blocked = loop_blocked_ports;
	if (!loop_clear_all_ready())
		return false;
	for (uint8_t port = MACHINE_MIN_PORT; port <= MACHINE_MAX_PORT; port++) {
		if (blocked & PORT_BIT(port)
		    && !loop_clear_port(port))
			return false;
	}
	return true;
}
