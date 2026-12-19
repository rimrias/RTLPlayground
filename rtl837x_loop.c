#pragma codeseg BANK3
#pragma constseg BANK3

#include "rtl837x_common.h"
#include "rtl837x_loop.h"
#include "rtl837x_port.h"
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

#define LOOP_MIN_PAYLOAD	46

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
__xdata bool loop_enabled;
static __xdata bool loop_fdb_trapped;
__xdata uint16_t loop_probe_ports;
__xdata uint16_t loop_blocked_ports;
__xdata uint16_t loop_detect_count;
__xdata uint8_t loop_last_tx_port;
__xdata uint8_t loop_last_rx_port;
static __xdata uint8_t loop_token[LOOP_TOKEN_LENGTH];

static bool loop_port_valid(uint8_t port) __reentrant
{
	return port >= MACHINE_MIN_PORT && port <= MACHINE_MAX_PORT;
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
	uint16_t user_mask = machine_detected.isRTL8373 ? PMASK_9 : PMASK_6;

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
	loop_enabled = false;
	loop_fdb_trapped = false;
	loop_blocked_ports = 0;
	stp_loop_blocked = 0;
	loop_probe_ports = machine_detected.isRTL8373 ? PMASK_9 : PMASK_6;
	loop_detect_count = 0;
	loop_last_tx_port = 0xff;
	loop_last_rx_port = 0xff;
	loop_new_token();
	timer_set(&loop_timer, LOOP_INTERVAL_TICKS);
}

void loop_set_enabled(bool enabled) __banked
{
	if (enabled && !loop_enabled)
		loop_new_token();
	loop_enabled = enabled;
	loop_reconfigure();
	timer_restart(&loop_timer);
}

bool loop_set_port(uint8_t port, bool enabled) __banked
{
	if (!loop_port_valid(port))
		return false;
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

	if (!loop_enabled || !timer_expired(&loop_timer))
		return;
	timer_reset(&loop_timer);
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
	bit = PORT_BIT(port);
	if (!(loop_blocked_ports & bit))
		return true;

	loop_blocked_ports &= ~bit;
	stp_loop_block(port, false);
	return true;
}

void loop_clear_all(void) __banked
{
	uint16_t blocked = loop_blocked_ports;

	for (uint8_t port = MACHINE_MIN_PORT; port <= MACHINE_MAX_PORT; port++) {
		if (blocked & PORT_BIT(port))
			loop_clear_port(port);
	}
}

bool loop_in(void) __banked
{
	__xdata uint8_t body;
	__xdata struct loop_payload *payload;
	uint8_t rx_port;
	uint16_t frame_len = uip_len;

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
