# Behind a proxy

A network puts a proxy in front of its servers: it has the players' connections, asks Mojang who they are, and brings each to a server
behind it. That server encrypts nothing and asks nobody. What it has to know - who somebody is, and from where - the proxy says, each in a
way of its own; and that it is the proxy that says it has to be sure, or anybody is anybody. None of this is vanilla's, so nothing of it is in
the jar. HAProxy's header is written from its text (`proxy-protocol.txt`, on haproxy.org); Velocity's payload and BungeeCord's from what is publicly
known of them, and neither has met a real one yet ("Tested", below). `docs/config.md` ("proxy") is the manual, with a recipe for each.

## Where things are

| Where | What |
|---|---|
| `src/server/login/forwarding.hpp`, `forwarding.cpp` | All of it that is pure: `Proxy` (the options, looked over), `open_proxy` (what a server does not start with), `read_velocity`, `read_bungee`, `read_proxy_header`, `AddressNet` |
| `src/server/login/prelogin.cpp` | Where each stands in a login: `on_header`, `handshake`, `login` (`Stage::Forward`), `is_brought` |
| `src/net/reactor.cpp` | `read_header`, and two numbers of `ReactorConfig`: `header_first`, `most_handshake` |
| `src/crypto/hmac.hpp` | The signature, and the comparison that does not tell how much of a secret was right |
| `src/server/options.hpp` | The group `proxy` |

## What each says, and why it is believed

| `proxy.mode` | Said | Believed because |
|---|---|---|
| `velocity` | In the login state: behind `hello` the server asks (`custom_query`, the channel `velocity:player_info`, one byte: the highest version it understands, 1), and the answer is the version, the address, the UUID, the name, the properties | 32 bytes in front of it are the HMAC-SHA256 of all of it by a secret that both have |
| `bungeecord` | In the handshake, whose address is `host \0 address \0 UUID [\0 properties as JSON]` | The connection comes from an address of `proxy.trusted`. Nothing in it is proof |
| `bungeeguard` | The same | A property `bungeeguard-token` is one of `proxy.tokens`, or the secret of `proxy.secret` / `proxy.secret_file`, wherever it comes from |

And beside any of them, or none, `proxy.haproxy`: HAProxy's PROXY protocol, a header in front of a connection's first byte - version 1, a line,
or 2, binary - that says from where somebody comes, and nothing of who it is. It is taken of `proxy.trusted` alone. A connection without one is
closed, a status ping too, and so is every one of anybody else.

- **Whom the proxy brings is who it says** (`Prelogin::is_brought`): the UUID, the properties, and with Velocity the name, which stands over the
  one of `hello`. From there on nothing differs from a login in online mode - the door, the join, the game.
- **`Conn::remote` is the player's address** once it is known, and so is everything made of it: `JoinInfo::remote`, the log, the bans by address
  (`access.md`), `Player::address`. A header says a port as well; Velocity and BungeeCord do not, and the port stays the connection's.
- **Whether the server is an online one** is `Settings::authenticates()`: it is in online mode itself, or its proxy is (`proxy.online_mode`).
  That is what a name that nobody knows is asked of Mojang by (`Names`, `Gate::known`), and what `login` says to the client - which shows no
  faces in its list of players without that word (`PlayerTabOverlay`: "showHead = this.minecraft.getConnection().onlineMode()") and has
  no key made for its chat (`ClientPacketListener.handleLogin`: "if (packet.onlineMode()) this.prepareKeyPair()"). Never ask
  `Settings::online_mode` for it: that says only whether *this* server encrypts and asks.
- **BungeeCord behind HAProxy**: `proxy.trusted` is asked twice, of the socket - may it send a header? - and of the address in the header - is it
  BungeeCord's? Whoever comes by HAProxy straight says who he is in vain. A header may say nothing (UNKNOWN; LOCAL, UNSPEC, UDP, a socket of
  UNIX's): then the connection keeps HAProxy's address, and HAProxy is trusted to send headers, not to bring anybody. So that is remembered
  (`Pre::unsaid`), and `read_bungee` is handed an address of nought, which nobody trusts.
- **A token is told to nobody.** Properties go to every client that is shown the player, so `bungeeguard-token` is taken out of them in every
  mode that reads them, asked for or not (`take_tokens`, the one place): with `velocity` too, whose proxy may have the plugin for other servers.
- **What was forwarded is bounded as a client reads it** (`ByteBufCodecs.GAME_PROFILE_PROPERTIES`: sixteen properties, a name of 64 letters, a
  value of 32767, a signature of 1024): one too many would close the connection of everybody who sees the player. A UUID of nought is
  refused: here it means nobody, and the console.
- **A handshake may be 98 KB only where BungeeCord writes into it** (`ReactorConfig::most_handshake`); elsewhere it is three kilobytes, its
  address 1024 letters (`ClientIntentionPacket.MAX_HOST_LENGTH`). Velocity's answer has the login state's 64 KiB.
- **What the client itself said of its way** (`allowed-connection-ids`, `access.md`) stands in front of the first NUL of a handshake that
  BungeeCord has written into. Whether a proxy passes a client's `?_id=` on at all is not known: behind one, that is tried before it is relied on.
- **The words** a player is told that is refused are `{"text": ...}`, JSON as all of the login state is: a client's language file has no key
  for them. What the log says beside them is why (`Denial::why`), and never what was wrong in a secret.
- A proxy's connection is not enciphered, so of the options of a login (`access.md`, "How a login goes") it has compression alone: from
  `login_acknowledged` on, as with any client. A proxy that deflates from `setup_compression` on, as up to 26.3, does not get through.
- What the server says of itself in a status, `/transfer` and cookies are as ever.

## What does not start

`open_proxy`, before anything that takes long:

- a mode with `online-mode=true`: the proxy's connection is not encrypted, and no session is Mojang's to know;
- `velocity` without a secret, `bungeeguard` without a token; `bungeecord` or a header with nobody trusted; a net that is none;
- **a proof that nobody would ask for**: a secret in another mode than these two, tokens in another than `bungeeguard`. The mode is forgotten, or
  is not the one that was meant, and the server would stand open while whoever set it up believes it shut;
- `bungeecord` with a net that has everybody in it - all of IPv4, or all of IPv6 that is given out (`AddressNet::holds_everybody`). With a header
  alone that is a warning: there it lets anybody choose his address, not who he is.

The secret is in the options or in a file of its own; what a file has is taken as Velocity takes it, its lines one behind the other. The file of the
options is made readable for its owner alone (`base::kOpenPrivate`), for it may have one.

## What is left to whoever runs it

- **`velocity` or `bungeeguard` is what we recommend.** `bungeecord` has three holes that this server cannot shut, for it sees nothing of them:
  1. *A proxy in `proxy.trusted` that does not forward.* BungeeCord's `ip_forward` is `false` until somebody changes it, and then it hands on what
     the client wrote behind its host's name (known of it, not run here). A client that writes an address and an operator's UUID there comes from
     the trusted address, in three parts, and is that operator - while honest players are told to enable forwarding. So **every** proxy in `trusted`
     has `ip_forward: true` before this server listens.
  2. *Whoever else has that address.* On the loopback, which is the default, that is every user and every program of the machine - and whatever
     lets strangers in there and speaks for them: a tunnel (ssh, ngrok, playit), or Docker's userland proxy, behind which every connection comes
     from the gateway of the bridge, or from the loopback.
  3. *Another machine that takes the address*, in a net where one may.
- **The port, in every mode.** With `velocity` and `bungeeguard` a stranger gets no further than being told so, but a token goes over the wire as it
  is, and what was signed once is signed for good (the protocol has no number that is used once): whoever reads the line between the two can say
  it again. So the server listens where only the proxy is (`server-ip`), or a firewall sees to it.
- Forge's marks in the address of a handshake (`\0FML3\0`) are not looked for: BungeeCord leaves them out where it forwards (known of it, not
  run here).
- Velocity's versions 2 to 4 are not asked for: 2 and 3 have the keys of clients of 1.19 in them, 4 has the fields of 1 (known of it likewise).
- HAProxy's checksum of its header (the TLV CRC32C) is passed over with the other TLVs, as its text allows a receiver that has none.

## Tested

Unit suite `Proxy` (vectors of RFC 4231 and of Python's hmac; both payloads cut at every byte; both headers), scenarios `proxy_*`, whose client
plays the proxy. **No real proxy has been run against it**: that is the user's to do.

1. *Velocity.* `velocity.toml`: `player-info-forwarding-mode = "modern"`, the server under `[servers]`; here `online-mode=false`, `proxy.mode`
   `velocity`, `proxy.secret_file` the path of its `forwarding.secret`. Join through it with a client of 26.4.1: the log says the player's own
   address and Mojang's UUID (`usercache.json`), the skin is there for a second player, faces are in the list of players. Join past it, at the
   server's own port: "This server requires you to connect with Velocity." Change a letter of the secret: "Unable to verify player details".
2. *BungeeCord.* `config.yml`: `ip_forward: true`, `online_mode: true`; here `proxy.mode` `bungeecord`. The same three; past it the words are
   BungeeCord's. With the plugin BungeeGuard on the proxy: `bungeeguard`, its token in `proxy.tokens`. And hole 1 above, which is only known of
   BungeeCord: `ip_forward: false`, and a client whose server address is one with an address and a UUID behind it.
3. *Velocity as BungeeGuard.* `player-info-forwarding-mode = "bungeeguard"`; here `proxy.mode` `bungeeguard` and `proxy.secret_file` as in 1.
4. *HAProxy.* A `server` line with `send-proxy`, then with `send-proxy-v2 check`: the status in the list of servers, a join, the address in the log,
   and no line a second about the checks.
5. Two servers behind one proxy, and `/server` between them, there and back: who comes back is put out nowhere ("You logged in from another
   location" would be a connection that the server had not seen end).
