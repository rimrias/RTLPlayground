#pragma codeseg BANK4
#pragma constseg BANK4

#include "rtl837x_common.h"
#include "rtl837x_loop.h"
#include "rtl837x_phy.h"
#include "rtl837x_port.h"
#include "rtl837x_phy.h"
#include "rtl837x_regs.h"
#include "rtl837x_sfr.h"
#include "rtl837x_stp.h"
#include "rtl837x_trap.h"
#include "machine.h"
#include "timer.h"
#include "uip.h"

extern __xdata uint8_t rx_headers[16];
extern __xdata uint8_t sfr_data[4];
extern __xdata uint8_t uip_buf[UIP_CONF_BUFFER_ALLOC_SIZE];
extern __xdata struct uip_eth_addr uip_ethaddr;
extern __xdata struct machine_runtime machine_detected;
extern volatile __xdata uint32_t ticks;

#define LOOP_MIN_PAYLOAD	46
#define LOOP_ASIC_POLL_TICKS	(SYS_TICK_HZ / 10)

struct loop_payload {
	uint8_t magic[4];
	uint8_t version;
	uint8_t tx_port;
	uint8_t switch_id[MAC_ADDR_LEN];
	uint8_t token[LOOP_TOKEN_LENGTH];
};

struct loop_packet {
	struct uip_eth_addr dst;
	struct uip_eth_addr src;
	struct rtl_tag rtl_tag;
	uint16_t ether_type;
	uint8_t payload[LOOP_MIN_PAYLOAD];
};

#define LOOP_O ((__xdata struct loop_packet *)&uip_buf[RTL_FRAME_DESC_SIZE])
#define LOOP_I ((__xdata struct loop_packet *)uip_buf)

static __xdata struct timer loop_timer;
static __xdata struct timer loop_second_timer;
__xdata bool loop_enabled;
__xdata enum loop_backend loop_backend;
static __xdata bool loop_fdb_trapped;
__xdata uint16_t loop_probe_ports;
__xdata uint16_t loop_blocked_ports;
__xdata uint16_t loop_detect_count;
__xdata uint8_t loop_last_tx_port;
__xdata uint8_t loop_last_rx_port;
static __xdata uint8_t loop_token[LOOP_TOKEN_LENGTH];
static __xdata uint16_t loop_asic_status;
static __xdata uint16_t loop_software_remaining_s;
static __xdata uint32_t loop_port_mask_work;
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

static bool loop_mac_is_self(const __xdata uint8_t *mac) __reentrant
{
	return !memcmp(mac, uip_ethaddr.addr, MAC_ADDR_LEN);
}

static bool loop_destination(const __xdata uint8_t *mac) __reentrant
{
	return mac[0] == 0x01 && mac[1] == 0x80 && mac[2] == 0xc2
	    && mac[3] == 0x00 && mac[4] == 0x00 && mac[5] == LOOP_MAC_LAST;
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
	uint16_t status = (uint16_t)loop_reg_get(RTL837X_RLDP_STATUS);
	uint16_t added = status & ~loop_asic_status;
	uint16_t removed = loop_asic_status & ~status;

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

static uint16_t loop_asic_user_mask(void) __reentrant
{
	return machine_detected.isRTL8373 ? PMASK_9 : PMASK_6;
}

static void loop_new_token(void) __reentrant
{
	get_random_32();
	memcpy(loop_token, sfr_data, sizeof(loop_token));
}

static void loop_fdb_update(uint16_t pmask) __reentrant
{
	uint16_t vid;
	uint8_t port;

	for (vid = 1; vid < 4095; vid++) {
		if (vlan_get(vid) < 0)
			continue;
		if (!(sfr_data[0] & 0x02))
			continue;
		port_l2mc_set(LOOP_MAC_LAST, vid, pmask);
	}
	for (port = MACHINE_MIN_PORT; port <= MACHINE_MAX_PORT; port++)
		port_l2mc_set(LOOP_MAC_LAST, port_pvid_get(port), pmask);
}

void loop_reconfigure(void) __banked
{
	uint16_t user_mask = loop_asic_user_mask();

	if (loop_backend == LOOP_BACKEND_ASIC_RLDP)
		return;
	if (!loop_enabled && !loop_fdb_trapped)
		return;
	loop_fdb_update(loop_enabled ? (PMASK_CPU | user_mask) : user_mask);
	loop_fdb_trapped = loop_enabled;
}

static void loop_build_frame(uint8_t port) __reentrant
{
	__xdata struct loop_payload *payload =
		(__xdata struct loop_payload *)LOOP_O->payload;

	LOOP_O->dst.addr[0] = 0x01;
	LOOP_O->dst.addr[1] = 0x80;
	LOOP_O->dst.addr[2] = 0xc2;
	LOOP_O->dst.addr[3] = 0x00;
	LOOP_O->dst.addr[4] = 0x00;
	LOOP_O->dst.addr[5] = LOOP_MAC_LAST;
	memcpy(LOOP_O->src.addr, uip_ethaddr.addr, MAC_ADDR_LEN);

	LOOP_O->rtl_tag.tag = HTONS(RTL_FRAME_TAG_ID);
	LOOP_O->rtl_tag.version = RTL_FRAME_TAG_VERSION;
	LOOP_O->rtl_tag.reason = 0;
	LOOP_O->rtl_tag.flags = HTONS(RTL_TAG_LEARN_DIS);
	LOOP_O->rtl_tag.pmask = HTONS(PORT_BIT(port));
	LOOP_O->ether_type = HTONS(LOOP_ETHERTYPE);

	memset(LOOP_O->payload, 0, sizeof(LOOP_O->payload));
	payload->magic[0] = LOOP_TX_MAGIC0;
	payload->magic[1] = LOOP_TX_MAGIC1;
	payload->magic[2] = LOOP_TX_MAGIC2;
	payload->magic[3] = LOOP_TX_MAGIC3;
	payload->version = LOOP_VERSION;
	payload->tx_port = port;
	memcpy(payload->switch_id, uip_ethaddr.addr, MAC_ADDR_LEN);
	memcpy(payload->token, loop_token, sizeof(loop_token));

	uip_len = sizeof(struct loop_packet);
}

void loop_init(void) __banked
{
	loop_fdb_trapped = false;
	loop_blocked_ports = 0;
	stp_loop_blocked = 0;
	loop_probe_ports = loop_asic_user_mask();
	loop_detect_count = 0;
	loop_last_tx_port = 0xff;
	loop_last_rx_port = 0xff;
	loop_backend = loop_asic_available()
	    ? LOOP_BACKEND_ASIC_RLDP : LOOP_BACKEND_SOFTWARE;
	loop_asic_status = 0;
	loop_interval_s = LOOP_DEFAULT_INTERVAL_S;
	loop_software_remaining_s = LOOP_DEFAULT_INTERVAL_S;
	timer_set(&loop_second_timer, SYS_TICK_HZ);
	loop_enabled = loop_backend == LOOP_BACKEND_ASIC_RLDP
	    && !!(loop_reg_get(RTL837X_RLDP_CTRL) & BITU16(RLDP_ENABLE_BIT));
	if (loop_backend == LOOP_BACKEND_ASIC_RLDP) {
		loop_probe_ports = (uint16_t)loop_reg_get(
		    RTL837X_RLDP_TX_PORT_MASK) & loop_asic_user_mask();
		if (!loop_probe_ports && !loop_enabled) {
			loop_probe_ports = loop_asic_user_mask();
			loop_reg_set(RTL837X_RLDP_TX_PORT_MASK,
			    loop_probe_ports);
		}
		loop_asic_status = 0;
		loop_asic_poll();
		timer_set(&loop_timer, LOOP_ASIC_POLL_TICKS);
		return;
	}
	loop_new_token();
	timer_restart(&loop_second_timer);
}

bool loop_asic_available(void) __banked
{
	return SOC_FAMILY == RTL837X;
}

bool loop_set_backend(enum loop_backend backend) __banked
{
	static __xdata uint32_t ctrl;
	static __xdata bool was_enabled;
	static __xdata uint16_t saved_probe_ports;
	static __xdata enum loop_backend previous_backend;

	if (backend != LOOP_BACKEND_SOFTWARE && backend != LOOP_BACKEND_ASIC_RLDP)
		return false;
	if (backend == LOOP_BACKEND_ASIC_RLDP && !loop_asic_available())
		return false;
	if (loop_backend == backend)
		return true;
	was_enabled = loop_enabled;
	saved_probe_ports = loop_probe_ports;
	previous_backend = loop_backend;
	if (backend == LOOP_BACKEND_ASIC_RLDP && was_enabled && stp_enabled)
		return false;
	if (backend == LOOP_BACKEND_ASIC_RLDP
	    && loop_interval_s > LOOP_MAX_ASIC_INTERVAL_S)
		return false;

	if (loop_enabled && !loop_set_enabled(false))
		return false;
	if (loop_blocked_ports && !loop_clear_all())
		goto restore_backend;
	if (backend == LOOP_BACKEND_ASIC_RLDP
	    && (loop_reg_get(RTL837X_RLDP_STATUS)
		|| (loop_reg_get(RTL837X_RLDP_CTRL)
		    & BITU16(RLDP_ENABLE_BIT))))
		goto restore_backend;

	if (loop_backend == LOOP_BACKEND_ASIC_RLDP) {
		ctrl = loop_reg_get(RTL837X_RLDP_CTRL);
		loop_reg_set(RTL837X_RLDP_CTRL,
		    ctrl & ~((uint32_t)BITU16(RLPP_ENABLE_BIT)));
		if (loop_reg_get(RTL837X_RLDP_CTRL) & BITU16(RLPP_ENABLE_BIT))
			goto restore_backend;
	}
	if (backend == LOOP_BACKEND_ASIC_RLDP) {
		loop_reg_set(RTL837X_RLDP_TX_PORT_MASK,
		    (loop_reg_get(RTL837X_RLDP_TX_PORT_MASK)
			& ~((uint32_t)loop_asic_user_mask()))
		    | saved_probe_ports);
		if ((loop_reg_get(RTL837X_RLDP_TX_PORT_MASK)
		    & loop_asic_user_mask()) != saved_probe_ports)
			goto restore_backend;
	}
	loop_reconfigure();
	loop_backend = backend;
	loop_fdb_trapped = false;
	loop_probe_ports = saved_probe_ports & loop_asic_user_mask();
	loop_last_tx_port = 0xff;
	loop_last_rx_port = 0xff;
	loop_asic_status = 0;
	if (backend == LOOP_BACKEND_ASIC_RLDP) {
		loop_enabled = false;
		loop_blocked_ports = 0;
		timer_set(&loop_timer, LOOP_ASIC_POLL_TICKS);
	} else {
		loop_enabled = false;
		loop_new_token();
		loop_software_remaining_s = loop_interval_s;
		timer_set(&loop_second_timer, SYS_TICK_HZ);
	}
	if (!was_enabled || loop_set_enabled(true))
		return true;

	if (backend == LOOP_BACKEND_ASIC_RLDP) {
		ctrl = loop_reg_get(RTL837X_RLDP_CTRL);
		loop_reg_set(RTL837X_RLDP_CTRL,
		    ctrl & ~((uint32_t)(BITU16(RLDP_ENABLE_BIT)
					| BITU16(RLPP_ENABLE_BIT))));
	}
	loop_backend = previous_backend;
	loop_fdb_trapped = false;
	loop_probe_ports = saved_probe_ports & loop_asic_user_mask();
	loop_last_tx_port = 0xff;
	loop_last_rx_port = 0xff;
	loop_asic_status = 0;
	if (previous_backend == LOOP_BACKEND_ASIC_RLDP) {
		timer_set(&loop_timer, LOOP_ASIC_POLL_TICKS);
	} else {
		loop_new_token();
		loop_software_remaining_s = loop_interval_s;
		timer_set(&loop_second_timer, SYS_TICK_HZ);
	}

restore_backend:
	if (was_enabled)
		loop_set_enabled(true);
	return false;
}

bool loop_set_enabled(bool enabled) __banked __reentrant
{
	static __xdata uint32_t ctrl;

	if (loop_backend == LOOP_BACKEND_ASIC_RLDP) {
		if (!loop_asic_available() || (enabled && stp_enabled))
			return false;
		ctrl = loop_reg_get(RTL837X_RLDP_CTRL);
		if (enabled) {
			if (!loop_asic_set_id(uip_ethaddr.addr))
				return false;
			loop_reg_set(RTL837X_RLDP_TIMER,
			    (loop_interval_ms() << 16) | loop_interval_ms());
			loop_reg_set(RTL837X_RLDP_AUX, RTL837X_RLDP_AUX_CFG);
			loop_reg_set(RTL837X_RLDP_TX_PORT_MASK,
			    (loop_reg_get(RTL837X_RLDP_TX_PORT_MASK)
				& ~((uint32_t)loop_asic_user_mask()))
			    | loop_probe_ports);
			if (loop_reg_get(RTL837X_RLDP_TIMER)
				!= ((loop_interval_ms() << 16) | loop_interval_ms())
			    || loop_reg_get(RTL837X_RLDP_AUX)
				!= RTL837X_RLDP_AUX_CFG
			    || ((loop_reg_get(RTL837X_RLDP_TX_PORT_MASK)
				& loop_asic_user_mask()) != loop_probe_ports))
				return false;
			loop_reg_set(RTL837X_RLDP_CTRL,
			    ctrl | BITU16(RLPP_ENABLE_BIT));
			ctrl = loop_reg_get(RTL837X_RLDP_CTRL);
			loop_reg_set(RTL837X_RLDP_CTRL,
			    ctrl | BITU16(RLDP_ENABLE_BIT));
		} else {
			loop_reg_set(RTL837X_RLDP_CTRL,
			    ctrl & ~((uint32_t)BITU16(RLDP_ENABLE_BIT)));
		}
		loop_enabled = !!(loop_reg_get(RTL837X_RLDP_CTRL)
		    & BITU16(RLDP_ENABLE_BIT));
		loop_asic_poll();
		timer_restart(&loop_timer);
		return loop_enabled == enabled
		    && (!enabled
			|| (loop_reg_get(RTL837X_RLDP_CTRL)
			    & BITU16(RLPP_ENABLE_BIT)));
	}

	if (enabled && !loop_enabled)
		loop_new_token();
	loop_enabled = enabled;
	loop_reconfigure();
	loop_software_remaining_s = loop_interval_s;
	timer_restart(&loop_second_timer);
	return true;
}

bool loop_set_interval(uint16_t seconds) __banked __reentrant
{
	static __xdata uint32_t value;

	if (seconds < LOOP_MIN_INTERVAL_S || seconds > LOOP_MAX_INTERVAL_S)
		return false;
	if (loop_backend == LOOP_BACKEND_ASIC_RLDP
	    && seconds > LOOP_MAX_ASIC_INTERVAL_S)
		return false;
	if (loop_backend == LOOP_BACKEND_ASIC_RLDP) {
		value = (uint32_t)seconds * 1000UL;
		loop_reg_set(RTL837X_RLDP_TIMER, (value << 16) | value);
		if (loop_reg_get(RTL837X_RLDP_TIMER)
		    != ((value << 16) | value))
			return false;
	}
	loop_interval_s = seconds;
	loop_software_remaining_s = seconds;
	timer_restart(&loop_second_timer);
	return true;
}

bool loop_set_mac(const __xdata uint8_t *mac) __banked
{
	return loop_backend != LOOP_BACKEND_ASIC_RLDP
	    || loop_asic_set_id(mac);
}

bool loop_set_port(uint8_t port, bool enabled) __banked __reentrant
{
	if (!loop_port_valid(port))
		return false;
	if (loop_backend == LOOP_BACKEND_ASIC_RLDP) {
		loop_port_mask_work = loop_reg_get(RTL837X_RLDP_TX_PORT_MASK);
		if (enabled)
			loop_port_mask_work |= PORT_BIT(port);
		else
			loop_port_mask_work &= ~((uint32_t)PORT_BIT(port));
		loop_reg_set(RTL837X_RLDP_TX_PORT_MASK, loop_port_mask_work);
		loop_port_mask_work = loop_reg_get(RTL837X_RLDP_TX_PORT_MASK);
		loop_probe_ports = (uint16_t)loop_port_mask_work
		    & loop_asic_user_mask();
		return !!(loop_port_mask_work & PORT_BIT(port)) == enabled;
	}
	if (enabled)
		loop_probe_ports |= PORT_BIT(port);
	else
		loop_probe_ports &= ~PORT_BIT(port);
	return true;
}

void loop_tick(void) __banked
{
	uint16_t links;
	uint16_t eligible;

	if (loop_backend == LOOP_BACKEND_ASIC_RLDP) {
		if (timer_expired(&loop_timer)) {
			timer_reset(&loop_timer);
			loop_asic_poll();
		}
		return;
	}
	if (!loop_enabled || !timer_expired(&loop_second_timer))
		return;
	do {
		timer_reset(&loop_second_timer);
		if (!--loop_software_remaining_s) {
			loop_software_remaining_s = loop_interval_s;
			break;
		}
	} while (timer_expired(&loop_second_timer));
	if (loop_software_remaining_s != loop_interval_s)
		return;
	loop_new_token();

	links = port_link_mask();
	eligible = loop_probe_ports & links & ~loop_blocked_ports;
	for (uint8_t port = MACHINE_MIN_PORT; port <= MACHINE_MAX_PORT; port++) {
		if (!(eligible & PORT_BIT(port)))
			continue;
		loop_build_frame(port);
		tcpip_output();
	}
}

bool loop_clear_port(uint8_t port) __banked
{
	uint16_t bit;

	if (!loop_port_valid(port))
		return false;
	if (loop_backend == LOOP_BACKEND_ASIC_RLDP) {
		loop_asic_poll();
		bit = PORT_BIT(port);
		if (!(loop_blocked_ports & bit))
			return true;
		if (port_to_sds_usage(port) == SDS_SFP)
			return false;
		loop_clear_admin_enabled = phy_admin_get(port);
		if (!loop_clear_admin_enabled)
			return false;
		loop_clear_before = loop_blocked_ports;
		if (!phy_admin_set(port, false)) {
			if (!phy_admin_set(port, true))
				phy_admin_set(port, true);
			return false;
		}
		delay(100);
		loop_asic_poll();
		if (loop_blocked_ports & bit) {
			if (!phy_admin_set(port, true))
				phy_admin_set(port, true);
			return false;
		}
		if (loop_blocked_ports & ~loop_clear_before) {
			if (!phy_admin_set(port, true))
				phy_admin_set(port, true);
			return false;
		}
		return phy_admin_set(port, true) || phy_admin_set(port, true);
	}
	bit = PORT_BIT(port);
	if (!(loop_blocked_ports & bit))
		return true;

	loop_blocked_ports &= ~bit;
	stp_loop_block(port, false);
	return true;
}

bool loop_clear_all(void) __banked
{
	uint16_t blocked = loop_blocked_ports;

	for (uint8_t port = MACHINE_MIN_PORT; port <= MACHINE_MAX_PORT; port++) {
		if (blocked & PORT_BIT(port)
		    && !loop_clear_port(port))
			return false;
	}
	return true;
}

bool loop_in(void) __banked
{
	__xdata uint8_t body;
	__xdata struct loop_payload *payload;
	uint8_t rx_port;
	uint16_t frame_len = uip_len;

	if (loop_backend == LOOP_BACKEND_ASIC_RLDP)
		return false;
	if (!loop_enabled || uip_len < TRAP_RX_HDR_SIZE + 2)
		return false;
	body = TRAP_RX_BODY();
	if (!loop_destination(uip_buf))
		return false;
	if ((uint16_t)body + 2 > frame_len) {
		uip_len = 0;
		return true;
	}
	if (uip_buf[body] != (LOOP_ETHERTYPE >> 8)
	    || uip_buf[body + 1] != (uint8_t)LOOP_ETHERTYPE)
		return false;

	uip_len = 0;
	if (body + 2 + sizeof(struct loop_payload) > frame_len)
		return true;

	payload = (__xdata struct loop_payload *)&uip_buf[body + 2];
	if (payload->magic[0] != LOOP_TX_MAGIC0 || payload->magic[1] != LOOP_TX_MAGIC1
	    || payload->magic[2] != LOOP_TX_MAGIC2 || payload->magic[3] != LOOP_TX_MAGIC3
	    || payload->version != LOOP_VERSION
	    || !loop_mac_is_self(LOOP_I->src.addr)
	    || !loop_mac_is_self(payload->switch_id)
	    || memcmp(payload->token, loop_token, sizeof(loop_token))
	    || !loop_port_valid(payload->tx_port))
		return true;

	rx_port = rx_headers[3] & 0x0f;
	if (!loop_port_valid(rx_port))
		return true;

	loop_last_tx_port = payload->tx_port;
	loop_last_rx_port = rx_port;
	if (!(loop_blocked_ports & PORT_BIT(rx_port))) {
		loop_blocked_ports |= PORT_BIT(rx_port);
		loop_detect_count++;
		port_l2_forget_port(rx_port);
		stp_loop_block(rx_port, true);
		print_string("LOOP: ");
		print_phys_port(payload->tx_port);
		print_string(" -> ");
		print_phys_port(rx_port);
		print_string(" blocked\n");
	}
	return true;
}
