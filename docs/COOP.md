# Co-op (experimental)

> **Experimental.** Co-op is new in v2026.11.29. An earlier developer version ran on a home network (LAN) between
> a Linux PC (the Windows build through Proton) and a Mac; this Host / Join version has so far been tested as two
> copies of the game on one PC.
> Expect problems; the [known limits](#known-limits) below are the ones found so far, not all of them.

Two players play through the same world together, in the style of the "seamless co-op" mods for the later Souls
games: no soul signs, the other player stays with you after a boss, and follows you when you travel to another area.
FROM's servers are long gone and nothing here talks to them: the host's own game is the server.

It works with the launcher's Windows, Linux (Proton) and Mac builds. The native Linux build has it too (the
Co-op row in its launcher, or `linux/native/play.sh`), but it has not been tested yet.

## Host

1. In the launcher, set **Co-op** to **Host**. It shows a join code of four words, for example
   **Join code: amber-tiger-lake-moon** (yours will be different). Send it to your friend. On the same Wi-Fi or
   home network your friend can type the address after **Same Wi-Fi:** instead (`192.168.x.x` and similar).
2. Press Play, load your character and play. The other player appears beside you once both of you are in the same
   area.

The Windows launcher shows the code for your own network only. To host over the internet from Windows, look up your
public IPv4 address (search the web for "what is my IP") and send your friend that address: it works in the Join box
like a code. The Linux launcher and the plain Mac one ask the router and show the internet code.

If the launcher says **"Your connection can't host over the internet"** instead of a code, swap roles: let your
friend host, and you join with their code. Only the host needs a connection that can host; the joining player
can be on any connection.

The join code is just the host's internet address written as words, so nothing else is needed to look it up. It
changes when the host's internet address changes (some providers change it now and then, or when the router
restarts): check the code before each session. It is not a password: anyone who has it can find your game.

The first time you host, Windows and macOS may ask whether the game may accept incoming connections. Allow it, or
the other player cannot get in. On Linux, a distribution with a firewall turned on (Fedora and Bazzite use
firewalld, for example) needs the ports below opened in it.

## Join

1. In the launcher, set **Co-op** to **Join** and type the host's join code in the box. Capitals, spaces
   instead of dashes, or just the first three letters of each word (`amb-tig-lak-moo`) all work. On the same
   network you can type the host's **Same Wi-Fi** address (`192.168.x.x`) instead; an IPv4 address, the host's
   Tailscale `100.x.x.x` address or a host name work too (not IPv6). Add `:port` to an address only if the host's
   router forwards a different outside port to the host's 36100 (for both TCP and UDP); normally there is nothing
   to add.
2. Press Play and load your character. You can start before the host does: your game keeps trying to connect until
   the host's game is up. You are brought to the host by yourself, beside them, once you are both in
   the game; if the host is in another area, your game takes you there first.

The joining player needs nothing opened on their network.

The other player sees your **character's name** (the one in your save) over your character and in messages such
as "<name> has left.". Behind the scenes each game also has an *online name*, which the players never see but which
has to differ between the two: on Mac and Linux it is the launcher's **Name** setting, on Windows your Windows user
name (or `DES_NAME=<name>` under Extra variables in the launcher). It is 3-16 letters, digits, `-` and `_`, starting with
a letter; otherwise the OS user name, otherwise `PS3Player`. When it is the same as the host's, or the joining player
starts before the host's game is up, the joining player's online name gets `-2` added, so you can both keep the
defaults. Two characters with the same name are fine.

## Linux (Proton build / AppImage, no launcher)

The Proton build has no launcher: set co-op on the command line.

- Host: `DES_COOP=host sh linux/play.sh`
- Join: `DES_COOP=join DES_COOP_JOIN=<the host's join code or address> sh linux/play.sh`

`DES_NAME=<name>` sets your name (default: your user name). Without a launcher there is no join code on the host's
side: `ip -4 addr` shows your addresses, and the host gives the `192.168.x.x` (or Tailscale `100.x.x.x`) one to the
other player, or the internet address for play over the internet (`DES_COOP_JOIN` takes it, or its join code).

## Saves

Co-op has saves of its own, in `coop/gamedata`. The first time you play co-op they are a copy of your normal saves,
so you start with the characters you already have. From then on they are separate: what you do in co-op stays in
co-op, and your normal saves are never touched. Delete `coop/gamedata` to start over from a fresh copy.

Co-op always plays the normal game files (from `game`), whatever the launcher's Game setting says: not the PC
Remaster mod and not My models. Boss rush and co-op do not mix: with the launcher's game set to Boss rush, the Co-op
setting is ignored.

## Network

- **Same home network (LAN):** works as it is. The joining player can use the join code or the host's
  **Same Wi-Fi** address (`192.168.x.x` and similar).
- **Over the internet:** normally nothing to set up. While the host's game runs it asks the host's router to
  forward **TCP and UDP port 36100** and **UDP port 3658** to the host's PC (UPnP, or NAT-PMP), and removes them
  when the game exits. The join code is the router's internet address.
- **The joining player needs nothing at all**, even on a phone hotspot or mobile internet: the two games' traffic
  goes through the host's game (a relay), which reaches them on the same path as their connection to it.
- **When the host's connection can't host** (the launcher says so: the router did not answer, UPnP may be off; the
  provider shares one address among its customers, *CGNAT*, common with mobile / 5G home internet; or the router is
  behind another router), first try the other way round: the friend hosts. If neither of you can host, the last
  resort is one of these:
  - **Port forwarding** by hand on the host's router: the same three ports to the host's PC.
  - **A VPN such as [Tailscale](https://tailscale.com)** (or ZeroTier): both players install it and sign in to the
    same network; the joining player uses the host's Tailscale address (`100.x.x.x`). Nothing has to be changed on
    either router, and it works behind CGNAT too.

If the joining player never appears, the usual cause is that these ports do not reach the host: a firewall prompt
that was declined, a firewall on the host, a router that did not open them, or a port forward that is missing or
points at the wrong PC.

## Known limits

- **Two players only**, one host and one who joins, each with their own copy of the game on their own computer.
- **Tested:** Host / Join as two copies on one Linux PC (Proton); the developer version between a Linux PC and a Mac
  on a LAN. Not tested: Host / Join between two computers, real Windows PCs, the native Linux build, play over the
  internet, most areas and bosses.
- **When the joining player goes down** they do not die: "YOU DIED" shows, and a few seconds later they get up next
  to the host with full health, losing nothing.
- **When the host dies**, the game's own death runs for the host (back to the archstone, souls dropped as usual),
  and the other player is brought back to them after a few seconds.
- **Boss kills count for both.** A boss killed together is also marked dead in the joining player's own world when
  they go home (when the host stops hosting).
- **"<name> has left." boxes** can pop up on either screen while the session reconnects (after a death, or when the
  host changes area); the game presses OK on them by itself. Any other message box open at that moment gets the
  same press.
- Before both players are in the game, the joining player may connect and drop a few times. That is expected; it
  settles once both are in the same area.
- Walking into another part of the same world, fog gates and the Nexus are not tested yet.

Developers: [COOP_DEV.md](COOP_DEV.md) has how it works and how it was tested.
