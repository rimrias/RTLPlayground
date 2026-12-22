
#include "uip/uip.h"
#include "udp_apps.h"

void udp_callbacks(void)
{
	if (uip_udp_conn == dhcpd_state.conn) {
		dhcpd_callback(uip_udp_conn->lport);
		return;
	}
	dhcp_callback(uip_udp_conn->lport); 	// let the application decide if this is for it or not
	syslog_callback(uip_udp_conn->lport);	// let the application decide if this is for it or not
	dns_callback(uip_udp_conn->lport);
	ntp_callback(uip_udp_conn->lport);
}