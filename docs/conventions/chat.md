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
nor is one of a player's counted then. A text that a command shows elsewhere than in the chat - a title, what is over
the hotbar - is no chat: whoever hides that is shown it all the same, and it is resolved for each who reads it as
`/tellraw`'s is (`Game::Scores::resolved`, with the reader); a dialog's texts nobody resolves. New cases go into the
talking part of `tools/vanilla/command_probe.py` before they are called done.

## Secure chat

`server/chat_session.hpp` has the parts and says which class of the jar each is. In online mode a client has a key pair that Mojang signed for
its player. It shows the public half once it has joined (`chat_session_update`: a *session*), and signs every message from then on, and every
message argument of a command. The server checks that, and passes the signature on: each client checks it again, and shows a line that is
wrong as an error, one without a signature as "not secure".

**One mistake is for good.** A client that finds one signature of a player's wrong, or a message whose number in its session is not above the
last one's (`SignedMessageValidator.KeyBased`), or one without a signature of somebody who has a session, believes that player nothing more until it takes another
session. So is a client that is sent a count, or the number of a signature, that it does not have: it leaves. Whatever is changed here is run past
`tests/unit/commands/chat_session_test.cpp`, whose clients are the jar's classes written down plainly, and `scenarios/chat.py`.

| What | Whose | Where |
|---|---|---|
| Mojang's keys | the server's: `Shared::services_keys()`, a thread of its own, behind a mutex | `server/login/services_keys.*` |
| A session: the key, the chain of what was said in it | its player's, and goes where that goes | `Player::chat_session` |
| ...as the others are told it | every game's: of its own players there, of the others in the roster | `Roster::Row::chat_session`, `RosterWord::kChatSession` |
| How far each player's lines have been told here | a game's, by the speaker's seat; who leaves takes along how far it has heard whom | `Relay::Spoken`, `Carried::heard` |
| What a client was sent and has not answered to; which signatures it has by number | its row's, and crosses as bytes | `Game::chat_to_` (`chat::Listener`), `chat::Carried` |
| The signatures themselves, each once; the lists of numbers, each once | a game's | `Game::chat_relay_` (`chat::Relay`) |

### Mojang's keys

`https://api.minecraftservices.com/publickeys` (`services-server`; vanilla looks the address up in Mojang's directory first), asked as the server starts wherever it
knows who somebody is (`Settings::authenticates()`: online mode, or behind a proxy that has asked), a day later again, and while there are none after five minutes, ten, twenty... (`RetryableFetch`).
Nobody waits for it but who logs in before the first answer: `login` says once whether chat is enforced, and a client shows its key once, so its login waits for that
word (`Prelogin::finish_login`, `ServicesKeys::when_answered`), through whichever door it came, and holds up nobody else's. A stop does not wait for an answer: a request
is given up in a fifth of a second (`session_http.hpp`), and the thread after a second whatever it is at. In offline mode nobody is asked, there is no thread, and a session is
passed over ("Ignoring chat session ... due to missing Services public key"), as it is where the keys could not be had.

A key is read (`may_show_key`) ten times, and then once a minute: a client shows one as it joins and another every other day, and to read one costs more than anything else a client may send
as often as it likes.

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

**No client is told a signed line of a session that is not behind the last one of that session it was told; where that cannot be known, the line goes without its
proof**, as `disguised_chat`: it reads the words, as nobody's. Lines of one player do not all go by one road - what is said to everybody goes by the hub, a whisper to another dimension by
an errand, a line that names somebody waits for the other games, who arrives is told what it missed -, so their order is not trusted anywhere. It is asked, at one place
(`Relay::said_by`, `may_prove`), of what this game knows:

- `Speaker` (`Game::speaker`): the seat of who said it and the session its readers were told it has. A line signed in another one, or by one whose key has run out or who has left, is
  nobody's; so is an unsigned one of a player who has a session (said before it showed its key).
- `Spoken`, one a seat: the last number of its session that everybody here may have heard, and up to seven readers who were told a later one apart. A line that is not below
  what its reader may have heard goes signed. When there are more than seven, the furthest of them counts as told to everybody: **it forgets that somebody has not heard a line, never that
  somebody has.** It is by the player *and* its session: a session's UUID is its client's to choose, and may be another player's.
- Who crosses brings how far it has heard whom (`Carried::heard`), and is told what it missed against that (`Relay::catch_up`): the same line again is left out, an older one nobody's.
  Until then it is told nothing signed (`Listener::catching_up`).

It costs a line one look, and a reader the test of a number and a flag; a hundred bytes a seat, from the first signed line on. A whisper is without its proof only if its
speaker said something else that its reader has heard before it came, and a public line only for the few who were whispered to in that moment.

What somebody missed on its way is told in the order it happened: what the hub had for it, what this game had said and the hub had not read, then one list (`Game::owed_`) of what
the hub and this game have said since. What the arrivals themselves sent on the way is read when all of them have been told that much (`Game::admit_arrivals`).

### What it costs

`bench "chat:"`. On the laptop, beside builds: a line to 500 players was 19 to 23 us unsigned, 41 to 50 us signed (it is 740 bytes instead of 100), 160 to 190 us where
there are a hundred different lists. A signature is 60 to 80 us, once a line, on the game's thread: a player says ten lines at once and then one a second, and
a line to 500 is 370 KB to encipher, which is a millisecond. Another thread would have to give the answer back before the player's next packet is read.
Mojang's signature of a key is 0.2 to 0.4 ms, once a login. Offline there is nothing: no thread, no list, a null pointer a player and an empty window.
A signed line is six kilobytes where it is kept for who is on the way: `SaidLog` has room for a megabyte of them, in the hub and in each game that says something, and not for more.

### Where this differs from vanilla

- A line that would be behind a later one goes without its proof, above. (In vanilla there is one road.)
- A line of commands that has more signatures than message arguments is wrong before any is checked; vanilla checks each, up to eight, and each is a key's work.
- A key too many is passed over, above. The log has the first refusal of a player's in a row, vanilla's has each.
- Whoever joins is told everybody's sessions in a packet behind the tab list, not in it.
- Mojang's answer that has no key in it is as none: asked for again in minutes, not in a day. And until the first answer the status says `enforcesSecureChat: false`, where vanilla does not
  tick before it has one (`MinecraftServer.buildServerStatus` asks): no client reads that.
- In offline mode vanilla asks Mojang too, and puts out who shows a key (it is of another UUID than the offline one). A vanilla client shows none to such a server.

Not there: text filtering (`text-filtering-config`: every `FilterMask` is `PASS_THROUGH`). `delete_chat` no vanilla server sends either: nothing in
the jar makes one (`ClientboundDeleteChatPacket` has no caller but its codec).

### How it is tested

`tests/unit/commands/chat_session_test.cpp` (keys, the chain, the lists, against the jar's classes), `scenarios/chat.py` (`Client.signed` is a vanilla client's side of it: `mc.ChatModel`), and
what an offline server makes of a client that says it signed: `records_probe -k chat_signed_lines -k chat_out_of_step`. The vanilla server of the probes
runs offline, where no client has a key: nothing that is signed has been compared with a running one.

### With a real client

A test client's idea of what a vanilla client believes is read from the jar, not seen. What to look for with two accounts, in online mode:

- no toast "Chat messages can't be verified" as one joins;
- no bar beside a line. A grey one says, when pointed at, "Unverified message. Cannot be reported." for a line without a proof, and "Server message. Cannot be reported." for
  one that is nobody's (`disguised_chat`: a line of the console's, or one that was overtaken). With "Only Show Secure Chat" on (Options, Chat Settings) the lines are still there;
- `/msg`, `/me` and, for an operator, `/say` the same; one goes through a portal, both talk on, and whisper from one dimension to the other;
- nowhere in red "Chat validation error". If it is there, the client's log says why: "Received message with invalid signature (is the session wrong, or signature cache out of sync?)", "Received
  out-of-order chat message from", "Received message with expired profile public key", "Received chat message from ..., but they have no chat session initialized and secure chat is enforced",
  or, of a key, "Failed to validate profile key for player".
