# Networking

## What works

- `net` shows the network settings, `ping <address>` checks a computer answers,
  and `hardware` lists the PCI devices.
- Folf-OS gets its address by itself (DHCP) the first time it is needed, and
  looks up names like `github.com` (DNS).
- It answers pings from other computers while waiting at the prompt.

## How it fits together

| File | Job |
|---|---|
| `X86_64/timer.c` | Counts milliseconds |
| `X86_64/pci.c` | Finds devices |
| `X86_64/e1000.c` | Sends and receives packets with the network card |
| `kernel/net.c` | ARP, IPv4, ping and UDP |
| `kernel/dhcp.c` | Gets an address |
| `kernel/dns.c` | Looks up names |
| `kernel/network_commands.c` | The commands |

There are no background tasks. Anything that waits must keep calling
`net_poll()`, which handles the packets that have arrived.

## Limits

- Cards: Intel e1000 (82540EM, 82543GC, 82545EM) and e1000e (82574L). These are
  the ones VMware, VirtualBox and QEMU can provide.
- No TCP yet, so no web pages or downloads. No IPv6 or Wi-Fi.
- Packets that were split into pieces are ignored.

## Safety

Packets come from strangers, so every length is checked before use. `make test`
runs the network code against a pretend network that loses, damages and fakes
packets.
