# Networking

## What works

- `net` shows the network settings, `ping <address>` checks a computer answers,
  and `hardware` lists the PCI devices.
- Folf-OS gets its address by itself (DHCP) the first time it is needed, and
  looks up names like `github.com` (DNS). Admins can also set it by hand.
- IPv4 and IPv6. See [IPv6](#ipv6).
- With several network cards, it uses one that has a cable. USB ones can be plugged
  in and pulled out at any time.
- `get <url> [file]` downloads a file, like
  `get https://example.com/ page.txt`. Ctrl+C stops it. A file that didn't arrive
  completely is never kept.
- Several programs can use the network at once, also as a server.
- `localhost` is this computer, so programs can talk to each other.
- It answers pings from other computers while waiting at the prompt.

## Which network cards work

All of these are for cables:

| | |
|---|---|
| Intel | 8254x, 82562 to 82583, I210, I211, I217, I218, I219, I225, I226, I350 and I354 |
| Realtek | RTL8139, 8169, 8101, 8168 and 8111, 8125, 8126, 8127, and other brands with the older ones |
| USB | Those that follow the standards ECM or NCM. That includes Realtek ones, docks and some phones. |

One of these is in most PCs. There is no driver that works for every card: each maker
has its own way, and only USB has a standard.

Tried in QEMU and VMware: Intel 82540, 82544, 82574 and 82576, Realtek 8139, and USB with
ECM. Nothing pretends to be the others, so they have only been tried with the pretended
cards of `make test`. **If one doesn't work on a real PC**, `hardware` shows its numbers.

These don't work yet: Broadcom, Atheros (Killer), Aquantia, VMware's vmxnet3, older
Android phones (RNDIS), and Wi-Fi. A USB adapter is a way around that.

## Setting it up

Open **Settings**, then **Network**. Everyone can look, and admins can change these for
everyone on the computer:

| Button | |
|---|---|
| **Automatic** | The router gives the address (DHCP). This is the normal way. |
| **Manual...** | Type the address, mask, router and DNS servers. It starts with those that work now. |
| **IPv6...** | An address like `2001:db8::50/64` and a router. Empty is automatic, and `off` switches it off. |
| **DNS...** | Use other DNS servers, and keep the rest. If the first doesn't answer, the second is asked. |
| **Name...** | The name of this computer, which most routers show in their list |
| **Connect** | Try again now |

On the text screen, `net manual` asks for the same, and `net auto` goes back.

It is saved in `/boot/network.txt`. In portable mode it is forgotten at shutdown.

```
name folf-os
address 192.168.1.50
mask 255.255.255.0
router 192.168.1.1
ipv6 2001:db8::50/64
router6 fe80::1
dns 1.1.1.1
dns 9.9.9.9
```

Without the line `address`, it is automatic. Without `ipv6`, IPv6 is too, and `ipv6 off`
switches it off. If something in the file is impossible, all
of it is ignored.

## IPv6

If the router has IPv6, Folf-OS uses it by itself. If it doesn't, nothing changes: names
are only looked up for IPv4, and nothing gets slower.

| `net` shows | |
|---|---|
| **IPv6** | The address for the internet. Folf-OS makes it from what the router says. |
| **IPv6 local** | Starts with `fe80`, and works only in your own network, even without a router |
| **IPv6 router** | Where everything else goes |

- The second half of an address is different in each network, and doesn't show the number
  of your network card. It stays the same in the same network.
- If a server has both kinds, IPv6 is tried first. If it doesn't answer within 3 seconds, IPv4
  is used, and for 10 minutes IPv4 comes first.
- In web addresses it needs brackets: `get http://[2001:db8::1]/file`.
- A network with only IPv6 works too.
- With IPv6, there is often no router that hides your computer from the internet, so switch on
  the firewall, here or in your router.

It was tried with the pretended network of `make test`, in QEMU, with a Linux router made for
it, and between two Folf-OS machines. It hasn't been tried at a real internet provider.

## Firewall

It is off until you switch it on, in **Settings > Firewall** or with `firewall on`. Only admins
can change it. When it is on:

- Others can only start something with your computer where a rule allows it. Everyone else gets
  no answer at all.
- Your programs can go anywhere, except where a rule blocks it. Answers always get back in.
- Programs on the same computer can always reach each other.

| Type | |
|---|---|
| `firewall` | The rules, and what was blocked lately |
| `firewall on`, `firewall off` | |
| `firewall allow tcp 22` | Let others in on a port |
| `firewall allow udp 5000-5010 from 192.168.1.0/24` | Only on these ports, and only from this network |
| `firewall allow from 192.168.1.5` | Everything from one computer |
| `firewall block tcp 25` | Programs here can't go to this port |
| `firewall block to 203.0.113.0/24` | or to these computers |
| `firewall remove 1` | Remove a rule. `firewall` shows the numbers. |
| `firewall ping off` | Don't answer pings |

- Without `tcp` or `udp`, a rule is for both. There can be 32 rules.
- "Lately" counts packets, and others usually try a few times. Only what a program was waiting
  for is in that list.
- An answer to a single packet (UDP) can come back for 3 minutes.
- New rules don't change connections that are open already.
- It is for the whole computer, so it can't tell programs apart. Linux programs follow it too,
  but `iptables` and `nft` don't work.

It is saved in `/boot/firewall.txt`, next to `network.txt`:

```
firewall on
ping on
allow tcp 22
```

A line that isn't a rule is ignored. In a portable Folf-OS, the rules are forgotten at shutdown.

## How it fits together

| File | Job |
|---|---|
| `X86_64/timer.c` | Counts milliseconds |
| `X86_64/pci.c` | Finds devices |
| `X86_64/network_drivers.c` | Finds network cards, and starts the right driver |
| `X86_64/intel.c` | Cards from Intel |
| `X86_64/realtek.c` | Cards from Realtek |
| `kernel/usb_network.c` | USB cards (ECM and NCM) |
| `kernel/network_cards.c` | The list of cards, and which one to use |
| `kernel/network_setup.c` | `/boot/network.txt` |
| `kernel/network_call.c` | What the Settings program uses |
| `kernel/firewall.c` | What may come in and go out |
| `kernel/firewall_text.c` | Reads and writes rules |
| `kernel/firewall_file.c` | `/boot/firewall.txt` |
| `kernel/firewall_call.c` | The `firewall` command, and what the Settings program uses |
| `kernel/net.c` | ARP, IPv4 and ping, and choosing between IPv4 and IPv6 |
| `kernel/ip6.c` | IPv6: its own addresses, neighbours and routers |
| `kernel/net_address.c` | Reads and writes addresses of both kinds |
| `kernel/udp.c` | Single packets (UDP) |
| `kernel/connections.c` | Connections (TCP): sends again what got lost, and puts data in order |
| `kernel/tcp.c` | One connection, for the kernel itself |
| `kernel/sockets.c` | What programs use: connections, packets, and names inside the computer |
| `kernel/socket_call.c` | The calls of our own programs |
| `kernel/http.c` | Asks web servers for files |
| `kernel/tls.c` | HTTPS: agrees on keys with the server, then encrypts everything (TLS 1.3) |
| `kernel/cipher.c` | Encrypts data and notices changes (ChaCha20-Poly1305) |
| `kernel/x25519.c` | Agrees on a secret while others listen |
| `kernel/number25519.c` | Calculating with the big numbers for that |
| `kernel/new_file.c` | Saves a download piece by piece |
| `kernel/download_command.c` | The `get` command |
| `kernel/dhcp.c` | Gets an address |
| `kernel/dns.c` | Looks up names |
| `kernel/network_commands.c` | The commands |

There are no background tasks. Anything that waits must keep calling
`net_poll()`, which handles the packets that have arrived.

## In your own programs

[connect.h](../programs/lib/connect.h) has what you need, for Folf-OS 1.5 or newer. A
connection is a file, so you read and write it like one:

```c
#include "connect.h"

int main() {
    int server = server_open(4000);

    while (server >= 0) {
        int friend = server_accept(server); // waits for someone
        file_write(friend, "Hello!\n", 7);
        file_close(friend);
    }
    print_problem("hello", server);
    return 1;
}
```

`wait_for_any` waits for several connections and the keyboard at the same time. The
program `chat` shows how: type `chat` on one computer, and `chat <address>` on
another. It also works with two windows and `chat localhost`. What you write there
isn't encrypted.

Both kinds of address work without doing anything. Only `connection_who` doesn't know IPv6:
it gives zeros. `network_who` in [network.h](../programs/lib/network.h) does, from 2.9 on.

## Limits

- One network card is used at a time, and 8 can be there. 2 of those can be USB ones.
- HTTPS needs a server with TLS 1.3 and ChaCha20-Poly1305. Most have both,
  GitHub Pages too.
- 64 connections at a time.
- There is no firewall. If a program opens a port, others on your network can connect to
  it. Programs can also open one that only this computer can use.
- **HTTPS doesn't check who the server is.** It stops others from reading along,
  but someone who controls the network could pretend to be the server. So don't
  trust a program only because it came over HTTPS.
- With plain HTTP, others on the network can read and change what you download.
- No Wi-Fi.
- IPv6 addresses only come from the router's messages (SLAAC) or by hand. Networks that only
  give them with DHCPv6 don't work.
- Big uploads over IPv6 use packets of 1280 bytes, which fit everywhere, and not the biggest
  that would be possible.
- Packets that were split into pieces are ignored.

## Safety

Packets come from strangers, so every length is checked before use. `make test`
runs the network code against a pretend network that loses, damages and fakes
packets. A pretend web server checks that a download is always either exactly right
or reported as failed. Pretended network cards check every step of
the drivers, and pretended USB cards send damaged blocks. The encryption is compared with values from another
program, and a pretend server tries to trick the HTTPS code.

## Thanks

Realtek doesn't publish how its newer cards work, and Intel's documents leave out some
mistakes of the cards. What to write where comes from the drivers of
[Linux](https://github.com/torvalds/linux) and [iPXE](https://ipxe.org). The code here is
our own.
