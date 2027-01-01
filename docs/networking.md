# Networking

## What works

- `net` shows the network settings, `ping <address>` checks a computer answers,
  and `hardware` lists the PCI devices.
- Folf-OS gets its address by itself (DHCP) the first time it is needed, and
  looks up names like `github.com` (DNS).
- `get <url> [file]` downloads a file, like
  `get https://example.com/ page.txt`. Ctrl+C stops it. A file that didn't arrive
  completely is never kept.
- It answers pings from other computers while waiting at the prompt.

## How it fits together

| File | Job |
|---|---|
| `X86_64/timer.c` | Counts milliseconds |
| `X86_64/pci.c` | Finds devices |
| `X86_64/e1000.c` | Sends and receives packets with the network card |
| `kernel/net.c` | ARP, IPv4, ping and UDP |
| `kernel/tcp.c` | Connections: sends again what got lost, and puts data in order |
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

## Limits

- Cards: Intel e1000 (82540EM, 82543GC, 82545EM) and e1000e (82574L). These are
  the ones VMware, VirtualBox and QEMU can provide.
- HTTPS needs a server with TLS 1.3 and ChaCha20-Poly1305. Most have both,
  GitHub Pages too.
- One connection at a time, and only ones that Folf-OS starts.
- **HTTPS doesn't check who the server is.** It stops others from reading along,
  but someone who controls the network could pretend to be the server. So don't
  trust a program only because it came over HTTPS.
- With plain HTTP, others on the network can read and change what you download.
- No IPv6 or Wi-Fi.
- Packets that were split into pieces are ignored.

## Safety

Packets come from strangers, so every length is checked before use. `make test`
runs the network code against a pretend network that loses, damages and fakes
packets. A pretend web server checks that a download is always either exactly right
or reported as failed. The encryption is compared with values from another
program, and a pretend server tries to trick the HTTPS code.
