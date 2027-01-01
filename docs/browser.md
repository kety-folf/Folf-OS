# The web browser

A browser for text, like in the early days of the web. It is a package, and it
needs Folf-OS 1.1 or newer:

```
pkg install browser
browser en.wikipedia.org/wiki/Arctic_fox
```

| Key | Does |
|---|---|
| Up, Down, Page Up, Page Down, Space, Home, End | Move through the page |
| Tab or Right, Shift+Tab or Left | Choose the next link, or the one before |
| Enter | Follow the link |
| Backspace | Back |
| `g` | Go to an address |
| `r` | Load the page again |
| `?` | Help, and some pages to try |
| Esc | Stop loading |
| `q` | Quit |

## Is it safe?

The top of the window says how the page arrived:

| Text | Means |
|---|---|
| not encrypted | Others on the way can read and change the page |
| encrypted, site not checked | Nobody can just read along, but **it could be a fake site** |

To check who a site really is, a browser needs a list of certificates to trust.
Folf-OS has one for [Linux programs](linux.md), but the browser can't use it yet. So don't believe anything important, and never use
it for secrets. It has no way to type a password anyway.

## Limits

- No pictures (only their description), scripts, forms, search boxes or logins.
  Pages that are made by a script are empty.
- Only the first 2 MB of a page, or less if there is little memory.
- Letters that the PC's font doesn't have become a similar one or a `?`.
- One program at a time can use the network.
- Some sites refuse it, or only work with newer kinds of HTTPS.

## How it works

The browser is a normal program. It asks the kernel for a page, turns it into
lines of text, and shows the part that fits in the window.

| File in `programs/packages` | Job |
|---|---|
| `browser.c` | Keys, history and loading |
| `browser/page.c` | Turns HTML into lines and links |
| `browser/characters.c` | Turns Unicode into the PC's characters |
| `browser/address.c` | Finds out where a link goes |
| `browser/screen.c` | Draws the window |

Pages come from strangers and are often broken, so `make test` also reads 60,000
pages made of random pieces. Whatever is in a page, it can only confuse the
browser itself: like any program, it can't touch the kernel or other programs.

To see what the browser makes of a page without starting Folf-OS, save the page
and run `build/tests/browser_test page.html 80`.
