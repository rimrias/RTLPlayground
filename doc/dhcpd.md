# DHCP server

RTLPlayground can provide DHCPv4 service on the switch management subnet. The
server listens on UDP port 67 and sends replies to UDP port 68. DHCP client
and server modes are mutually exclusive.

DHCPD is disabled after boot unless a `dhcpd on` command is replayed from the
saved configuration.

```text
dhcpd on
dhcpd off
dhcpd status
dhcpd leases
dhcpd clear
dhcpd clear <client-mac>
dhcpd pool <start-ip> <end-ip>
dhcpd netmask <ip>
dhcpd gateway <ip>
dhcpd dns <primary-ip> [<secondary-ip>]
dhcpd lease <seconds>
```

For example:

```text
dhcpd pool 192.168.10.100 192.168.10.115
dhcpd netmask 255.255.255.0
dhcpd gateway 192.168.10.1
dhcpd dns 192.168.10.1 1.1.1.1
dhcpd lease 3600
dhcpd on
```

## Defaults

If no DHCPD-specific configuration exists, the server copies the current
management network settings:

- netmask: the switch management netmask;
- gateway: the switch default gateway;
- pool: `.100` through `.115` in the management subnet;
- fallback pool: `.200` through `.215` when the switch management IP is
  already in `.100` through `.115`;
- lease time: 3600 seconds.

The fallback keeps the switch address outside the default pool without
requiring DHCPD-specific configuration.

## Configuration checks

`dhcpd on` succeeds only when:

- the pool start is not greater than its end;
- the pool contains at most 32 addresses;
- the pool and gateway are in the switch management subnet;
- the switch address, network address, broadcast address, and gateway are not
  in the pool;
- the netmask is contiguous and non-zero;
- the lease time is at least 60 seconds.

The CLI and Web UI accept lease times from 60 through 65535 seconds. DNS is
optional; `0.0.0.0` is omitted from DHCP replies.

Changing the pool clears existing leases. Changing the DHCPD netmask or
gateway stops the server and clears the leases, so start it again after the
configuration is complete.

## Lease handling

The server keeps up to 32 leases in RAM:

| State | Meaning |
|---|---|
| `offered` | A DHCPOFFER has been sent; the entry expires after 60 seconds |
| `bound` | A DHCPREQUEST was accepted; the configured lease time applies |
| `declined` | The client rejected the address; it is quarantined for 300 seconds |

The status count includes all occupied entries, including declined addresses.
`dhcpd leases` and the Web UI also show quarantined entries.

Leases are not saved to flash. They are lost on reboot, when the server is
stopped, when the pool changes, or when the DHCP client is started.

`dhcpd clear` removes all entries. `dhcpd clear <client-mac>` removes one
matching offered, bound, or declined entry.

## Protocol behaviour

The server handles:

- DHCPDISCOVER with DHCPOFFER;
- DHCPREQUEST with DHCPACK or DHCPNAK;
- DHCPRELEASE for a matching bound lease;
- DHCPDECLINE by quarantining the offered address for 300 seconds.

DHCP offers and acknowledgements contain:

- message type;
- server identifier;
- lease time;
- subnet mask;
- router;
- up to two DNS servers;
- renewal and rebinding times.

When a client does not request a broadcast reply, OFFER and ACK packets use
the assigned IPv4 address and client MAC as the destination. DHCP relaying is
not supported: packets with a non-zero `giaddr` are discarded.

The server does not implement DHCPINFORM, DHCPv6, or BOOTP relay.

## DHCP client exclusivity

Starting DHCPD stops an active DHCP client before the server socket is opened.
Running `ip dhcp` does the reverse and stops DHCPD before starting the client.

When the Web UI enables DHCPD while the switch currently obtains its management
address through DHCP, it first asks to keep the current IP, netmask, and gateway
as static values.

## Web UI and API

The DHCP server tab can configure and enable the server, inspect leases, and
clear entries.

Before applying, the Web UI validates the pool order and size, subnet, switch
address, reserved addresses, gateway, contiguous netmask, and lease time. An
invalid value is shown with a red field border and an explanation beside the
form. If the firmware still rejects a command, the error response is surfaced
and the remaining apply commands are not sent.

The authenticated `/dhcpd.json` endpoint returns the current configuration and
lease table. Configuration and lease operations are sent through the existing
authenticated `/cmd` endpoint.

## Configuration persistence

The following commands are retained when the configuration is saved:

```text
dhcpd pool ...
dhcpd netmask ...
dhcpd gateway ...
dhcpd dns ...
dhcpd lease ...
dhcpd on
dhcpd off
```

`status`, `leases`, and `clear` are runtime-only commands. When the Web UI
saves the configuration, old DHCPD settings are replaced by the latest value
for each category.

## Troubleshooting

If `dhcpd on` reports an invalid configuration, check the pool size, subnet,
reserved addresses, netmask, and lease time.

If clients do not receive leases, verify that:

- no other DHCP server is active in the management VLAN;
- DHCP relay is not being used;
- UDP ports 67 and 68 are not filtered between the client and switch;
- the pool still has a non-quarantined address available.
