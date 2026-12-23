# DHCP server

RTLPlayground can provide DHCPv4 service on a `/24` subnet. The server
listens on UDP port 67 and sends replies to UDP port 68. DHCP client and
server modes are mutually exclusive: starting either mode while the other is
active is rejected.

The service defaults to the management VLAN and management IPv4 address. It
can instead be bound to another VLAN and use a service address in that VLAN's
client `/24`.

DHCPD is disabled after boot unless `dhcpd on` is replayed from the saved
configuration.

```text
dhcpd on
dhcpd off
dhcpd status
dhcpd leases
dhcpd clear
dhcpd clear <client-mac>
dhcpd pool <first-host-octet> <count>
dhcpd pool <start-ip> <end-ip>
dhcpd netmask 255.255.255.0
dhcpd gateway <ip>
dhcpd dns <primary-ip> [<secondary-ip>]
dhcpd lease <seconds>
dhcpd settings <hex-encoded-settings>
```

The second `pool` form is retained for compatibility. The server always uses
the service address's first three octets.

For example:

```text
dhcpd off
dhcpd pool 100 8
dhcpd gateway 192.168.10.1
dhcpd dns 192.168.10.1 1.1.1.1
dhcpd lease 3600
dhcpd on
```

## Defaults

When no DHCPD-specific configuration exists:

- VLAN: follow the management VLAN;
- service IP: follow the switch management IP;
- netmask: the switch must use `255.255.255.0`;
- gateway: inherit the switch default gateway when it belongs to the service
  `/24`;
- DNS 1: inherit the first system DNS server when no DHCPD DNS 1 is configured;
- pool: `.100` through `.107`;
- lease time: 3600 seconds.

The service IP and an applicable gateway are skipped if they fall inside the
pool. There is no separate fallback pool.

## Service VLAN and address

The Web UI provides a service VLAN selector, service IP, pool start/end,
gateway, two DNS servers, lease duration, and Option 43.

- VLAN `0` means “follow the current management VLAN.”
- A blank service IP reuses the management address.
- A non-management service VLAN may serve a different `/24`.
- The service IP must be a usable unicast address in the selected `/24`.
- If the selected VLAN is the management VLAN, the service IP must equal the
  management IP.

The Web UI validates the complete form before sending a command:

- pool and server addresses must be usable IPv4 addresses in the same `/24`;
- pool order, `.1` through `.254` bounds, and at least one usable address;
- explicit gateway syntax, `/24`, service-IP equality, and existing BOUND or
  DECLINED lease collisions;
- DNS syntax;
- lease duration 1 through 65535 seconds;
- Option 43 HEX or printable-ASCII length of 1 through 32 bytes.

Rejected inputs receive a field error, red field highlighting, and an inline
explanation. Invalid input is not sent to `/cmd`. Editing the affected field
clears its stale error. The firmware still validates the encoded command and
preserves the previous runtime settings when it rejects a request.

The VLAN, service IP, and pool cannot be changed while DHCPD is running.
Stop DHCPD before changing them.

## Configuration checks

`dhcpd on` succeeds only when:

- management addressing is static;
- the management netmask is `255.255.255.0`;
- a management/service VLAN is available;
- the selected service VLAN exists in the VLAN table;
- the service IP is usable and matches the service `/24`;
- the pool starts at host octet 1 or later and ends at 254 or earlier;
- the pool contains at most 254 candidate addresses;
- at least one pool address remains after reserving the service IP and any
  applicable gateway;
- an explicitly configured gateway is usable in the service `/24`;
- the lease time is between 1 and 65535 seconds.

The server and gateway may be inside the configured range; they are skipped
during allocation. Network and broadcast addresses are outside the accepted
`.1`-`.254` range.

Changing the gateway to an address with an OFFERED entry clears that
uncommitted offer. A gateway change onto a BOUND or DECLINED address is
rejected, so an active client lease or a known address conflict is not
converted into a server/client IP collision. Other leases are preserved.

`dhcpd netmask` is retained for compatibility but only accepts the current
`255.255.255.0` netmask.

## Lease handling

The server has 254 candidate lease slots and tracks them with explicit states:

| State | Meaning |
|---|---|
| `offered` | A DHCPOFFER has been sent; the entry expires after 30 seconds |
| `bound` | A DHCPREQUEST was accepted; the configured lease time applies |
| `declined` | The client rejected the address; it is quarantined for 600 seconds |

The status count includes all occupied entries, including declined addresses.
The CLI and Web UI show quarantined entries.

Leases are not saved to flash. They survive `dhcpd off` in RAM and continue
counting down while the server is stopped, so an unexpired entry can continue
after a restart on the same service VLAN/address. They are cleared by reboot,
pool/service-address changes, explicit `dhcpd clear`, or an individual MAC
clear.

`dhcpd clear` removes all entries. `dhcpd clear <client-mac>` removes one
matching offered, bound, or declined entry.

## Protocol behavior

The server handles:

- DHCPDISCOVER with DHCPOFFER;
- DHCPREQUEST with DHCPACK or DHCPNAK;
- DHCPRELEASE for a matching bound lease;
- DHCPDECLINE by quarantining the offered address for 600 seconds.

DHCP offers and acknowledgements contain:

- message type;
- server identifier;
- lease time;
- subnet mask;
- router, when usable;
- up to two DNS servers;
- Option 43, when configured.

DHCPOFFER is broadcast. A DHCPACK to a renewing client with `ciaddr` uses the
client IPv4 address and MAC as its destination. Initial exchanges use
broadcast delivery.

The server does not support DHCP relays. Packets with non-zero `giaddr` are
discarded. Multicast and all-zero client MAC addresses are also discarded.

The option parser validates the complete option sequence, requires an END
option, and rejects malformed lengths or duplicate message-type options.

## Option 43

The Web UI accepts Option 43 as:

- HEX: 1-32 bytes, written as two hexadecimal digits per byte;
- ASCII: 1-32 printable characters.

Select `None` to omit the option.

The encoded `dhcpd settings` command stores the service VLAN, lease, service
IP, gateway, DNS servers, pool first/count, and Option 43. It is primarily used
by the Web UI and saved configuration.

## DHCP client exclusivity

Starting DHCPD while the DHCP client is active fails without stopping the
client. Starting the DHCP client while DHCPD is active also fails.

The Web UI therefore requires the switch management address to be static
before enabling DHCPD. To change between modes:

1. stop the current service;
2. select the other addressing mode;
3. start the desired service.

Management IP, default gateway, netmask, or management-VLAN changes are
rejected while DHCPD is running.

Deleting the active service VLAN is also rejected while DHCPD is running.
Stop DHCPD before deleting or replacing that VLAN.

## Web UI and API

The DHCP server page can:

- select a service VLAN;
- set a custom service IP on another VLAN;
- configure the `/24` pool, gateway, DNS, and lease;
- configure Option 43;
- inspect and clear explicit lease states.

The authenticated `/dhcpd.json` endpoint returns current configuration,
capacity, usage, and a paged lease table. Lease entries are returned in
32-slot pages. A request may use:

```text
/dhcpd.json?offset=<slot>
```

The response contains `nextOffset`; `0` marks the last page. The `settings`
field is the hexadecimal representation used by `dhcpd settings`.

Configuration and lease operations are sent through the authenticated
`/cmd` endpoint.

## Configuration persistence

The settings blob is persisted by:

```text
dhcpd settings <hex>
dhcpd on
```

The legacy commands remain available and are also saveable:

```text
dhcpd pool <first> <count>
dhcpd gateway <ip>
dhcpd dns <primary> [<secondary>]
dhcpd lease <seconds>
dhcpd on
dhcpd off
```

`status`, `leases`, and `clear` are runtime-only.

## Troubleshooting

If `dhcpd on` fails, check:

- the management address is static and uses `/24`;
- DHCP client mode is stopped;
- the service VLAN/address are valid;
- the explicit gateway is in the service `/24`;
- the pool has at least one address after service/gateway reservations;
- the lease time is 1-65535 seconds.

If clients receive no lease, verify that:

- no competing DHCP server is active;
- DHCP relay is not required;
- UDP ports 67 and 68 are allowed;
- the configured service VLAN reaches the clients;
- the pool is not exhausted or fully quarantined.
