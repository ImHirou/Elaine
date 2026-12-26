# Chat

Whatever reaches a client's chat leaves through `server/chat.cpp`. A player's words go out by
`broadcast_chat` / `send_chat`, and nothing else sends `player_chat`: its first field is a count per recipient
that the client checks, kept in `chat_one`. The server's own words go out by `system_message` /
`broadcast_system`, which ask what the recipient shows (`ChatVisiblity`). A command that says something takes
a `message` argument and `Commands::chat_message`, which decides whose words they are. **What is said to everyone
is said to the server**: `broadcast_chat`, `broadcast_system` and the operators' broadcast tell this game's players
and hand the same to the hub for the other games (`Game::tell_everyone`, a player's words as their parts:
`dimensions.md`, "What everyone hears") - so a new thing for all is written with one of the three, never with a loop
over `players_`, which is one dimension's. **What a player decides the size of** is in a line only as `display_name`
and `item_display_name` give it (`fits_a_line`: a name of four kilobytes at the most, nothing nested so deep that a client
would close its connection over it); and a line that fits no frame is not sent (`try_write_packet`, `fits_stored`) -
nor is one of a player's counted then. New cases go into the
talking part of `tools/vanilla/command_probe.py` before they are called done.

## Secure chat

`server/chat_session.hpp` has the parts and says which class of the jar each is. In online mode a client has a key pair that Mojang signed for
its player. It shows the public half once it has joined (`chat_session_update`: a *session*), and signs every message from then on, and every
message argument of a command. The server checks that, and passes the signature on: each client checks it again, and shows a line that is
wrong as an error, one without a signature as "not secure".

**One mistake is for good.** A client that finds one signature of a player's wrong, or a message whose number in its session is not above the
last one's (`SignedMessageValidator.KeyBased`), believes that player nothing more until it takes another session. So is a client that is
sent a count, or the number of a signature, that it does not have: it leaves. Whatever is changed here is run past
`tests/unit/commands/chat_session_test.cpp`, whose clients are the jar's classes written down plainly, and `scenarios/chat.py`.

| What | Whose | Where |
|---|---|---|
| Mojang's keys | the server's: `Shared::services_keys()`, a thread of its own, behind a mutex | `server/login/services_keys.*` |
| A session: the key, the chain of what was said in it | its player's, and goes where that goes | `Player::chat_session` |
| ...as the others are told it | every game's: of its own players there, of the others in the roster | `Roster::Row::chat_session`, `RosterWord::kChatSession` |
| What a client was sent and has not answered to; which signatures it has by number | its row's, and crosses as bytes | `Game::chat_to_` (`chat::Listener`), `chat::Carried` |
| The signatures themselves, each once; the lists of numbers, each once | a game's | `Game::chat_relay_` (`chat::Relay`) |

### Mojang's keys

`https://api.minecraftservices.com/publickeys` (`services-server`; vanilla looks the address up in Mojang's directory first), asked as the server starts wherever it
knows who somebody is (`Settings::authenticates()`), a day later again, and while there are none after five minutes, ten, twenty... (`RetryableFetch`).
Nobody waits for it but who logs in before the first answer: `login` says once whether chat is enforced, so the thread that has asked the session
server about a player waits for that word (`wait_for_the_first`), as vanilla's whole server does. In offline mode nobody is asked, there is no
thread, and a session is passed over ("Ignoring chat session ... due to missing Services public key"), as it is where the keys could not be had.

**`enforces_secure_profile`** is `enforce-secure-profile`, online mode, *and* the keys being there: asked anew each time, never kept. Then who has no session says
nothing: no message, and no command with a message argument (`Game::unpack_chat`, `sign_arguments`, `on_chat_command`). A session's owner
signs whether it is enforced or not.

### What a player says

`on_chat` and `on_chat_command`, in the jar's order: what the client says it has seen (`Window`: a client out of step is put out), the characters, then the
signature (`Session::unpack`) - and only then is it said. A `cmd::Source` has the signed arguments of its line by their names (`signing`,
`CommandSigningContext`): `chat_message` takes what was said from there, whoever `execute as` has made the one who says it. What can be signed is what
`Game::signable` finds: message arguments in front of a redirect to the root - behind `execute ... run` a client signs nothing, and the words are nobody's.

### A line on its way

`encode_chat` begins it (`Relay::begin`), `chat_one` tells it to one (`Relay::tell`). `Reach` says to whom: everybody, some, or one who was between
two games. Everything of the packet is the same for all but the count and *what its sender had seen*: up to twenty signatures of 256 bytes, each as the number that the
reader's client has it by, of the last 128 it was sent (`MessageSignatureCache`). Two clients that were sent the same lines have the same list, and
one that joined later has the front part of it. So a list is kept once for all who have it, and a line is put into its numbers once a list; two lists
that become the same are one from then on.

**A line that was overtaken is nobody's.** What is said to everybody crosses by the hub, in the order it was said. A whisper to another dimension comes by another
road, and may come behind a later line of the same player, or in front of an earlier one. To a client that has heard the later one the earlier is
told as `disguised_chat`: it reads the words, without a proof. The same where a line comes that was signed in a session its sender has left (`Game::doubt_chat`).

### What it costs

`bench "chat:"`. On the laptop, beside a build: a line to 500 players was 19 us unsigned, 41 us signed (it is 740 bytes instead of 100), 160 us where
there are a hundred different lists. A signature is 60 to 80 us, once a line, on the game's thread: a player says ten lines at once and then one a second, and
a line to 500 is 370 KB to encipher, which is a millisecond. Another thread would have to give the answer back before the player's next packet is read.
Mojang's signature of a key is 0.2 to 0.4 ms, once a login. Offline there is nothing: no thread, no list, a null pointer a player and an empty window.

### Where this differs from vanilla

- An overtaken line, above. (In vanilla there is one road.)
- A line of commands that has more signatures than message arguments is wrong before any is checked; vanilla checks each, up to eight.
- What is refused counts against a player's limit of messages in a row, as what is said does.
- Whoever joins is told everybody's sessions in a packet behind the tab list, not in it.
- Mojang's answer that has no key in it is as none: asked for again in minutes, not in a day.

Not there: text filtering (`text-filtering-config`: every `FilterMask` is `PASS_THROUGH`). `delete_chat` no vanilla server sends either: nothing in
the jar makes one (`ClientboundDeleteChatPacket` has no caller but its codec).

### How it is tested

`tests/unit/commands/chat_session_test.cpp` (keys, the chain, the lists, against the jar's classes), `scenarios/chat.py` (`Client.signed` is a vanilla client's side of it: `mc.ChatModel`), and
what an offline server makes of a client that says it signed: `records_probe -k chat_signed_lines -k chat_out_of_step`. The vanilla server of the probes
runs offline, where no client has a key: nothing that is signed has been compared with a running one.

### With a real client

A test client's idea of what a vanilla client believes is read from the jar, not seen. What to look for with two accounts, in online mode: no toast "Chat messages can't be verified"
as one joins; no grey bar with "Not secure" beside a line (Options, Chat Settings, "Only Show Secure Chat" on: the lines are still there); `/msg`,
`/me` and, for an operator, `/say` the same; one goes through a portal and both talk on; and nowhere in red "Chat validation error", nor "Failed to validate" in the
client's log.
