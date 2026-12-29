# The remote console (RCON), and the query

Two doors beside the game's own, both shut unless `server.properties` opens them: lines run from outside, and the server list's old question.

## Where things are

| Where | What |
|---|---|
| `src/net/rcon.hpp`, `rcon.cpp` | The bytes, without a socket or a clock: a packet read and written, an answer cut, the password compared, `Door` (who waits before the next is looked at); the query's questions, answers and tokens |
| `src/server/remote_console.hpp`, `.cpp` | `RemoteConsole`: the thread `rcon`, its connections, what the settings open |
| `src/server/commands/listener.hpp` | `cmd::Listener`: who runs one line and is told in one piece what came of it (`RconConsoleSource`) |
| `src/base/platform_sockets.hpp`, `_linux.cpp`, `_win.cpp` | Sockets for what is asked seldom (`platforms.md`). The players' are the reactor's |

## The settings

Vanilla's, with vanilla's defaults: `enable-rcon` (false), `rcon.port` (25575), `rcon.password`, `broadcast-rcon-to-ops` (true),
`broadcast-console-to-ops` (true), `enable-query` (false), `query.port` (25565). Both listen at `server-ip`. A port there is none of, no password,
an address that is taken: it is said in vanilla's words, that door stays shut, and the server goes on. The password is read as Java reads it in
the file (`\:` is a colon); given as a flag it stands in the list of processes for everybody on the machine: the file is its place. What RCON
says goes over the net as it is: outside a private network it wants a tunnel, as vanilla's does.

## A thread of its own

It is no part of the hub: the hub sleeps on a bell (a futex), and what waits for sockets sleeps in `poll`; and the hub is what every join and
every word between two dimensions goes through. The thread is there only while one of the two doors is open, sleeps without a limit while nobody
says anything, and touches nothing of a game's. No tick pays for it but with the line itself.

A line's way: this thread → a ring → the hub (`Hub::read_console`) → `MailKind::kConsole`, with a `cmd::Listening` for a parcel → the overworld's
game, which runs it where it runs the console's (`Game::run_console`), at the world's spawn, with every right, as "Rcon".

## How a line's answer comes back

**The source has a share of its listener (`cmd::Source::listener`), and the answer goes out when the last copy of that source has gone.** Nobody
says "the line is done", because nobody knows: a line may be held for Mojang's answer, or go on in a search - and those hold a copy of its
source, since they still have something to tell it. So:

- Whoever keeps a `cmd::Source` keeps it for as long as something may still be said to it, and **no longer**: one that is left lying in a list
  is an admin who waits for ever. What a run keeps its memory for lets go of its sources when it is over.
- What a source is told is `Game::command_success`, `command_failure`, `command_message` and nothing else; each has its line for a listener, as it
  has one for a command block. Every dimension that a line reaches tells it by itself, one after the other (`command-execution.md`), and a search that
  ends in another one later (`Listener::hear` has a mutex for that).
- `getString` of each message, one straight behind the other, without a line's end: vanilla's (`buffer.append(message.getString())`). The log
  has nothing of it but what `log_admin_commands` writes of any source that is not the console: "[Rcon: ...]".
- `broadcast-rcon-to-ops` and `broadcast-console-to-ops` are `shouldInformAdmins`: off, neither the operators nor the log read what was done.

## What is answered

`RconClient.run`, packet by packet: 3 is the password (answered with type 2 and the request's id, or with -1), 2 a line (-1 before the password),
any other "Unknown request <hex>" - which is what clients send behind a line to find the end of its answer. A wrong password takes away what a right
one gave. The text is what stands before the first nought, and never a packet's last byte. An answer is 4096 characters a packet - Java's, so a
letter beyond the BMP is two -; one of nothing is one packet of nothing.

## The door

Ours: vanilla has none.

- **A wrong password** costs nothing four times; the fifth and each behind it keep the door shut for that address, for 1, 2, 4, 8, 16 seconds:
  nothing is looked at meanwhile, whichever connection it comes by, a right one neither. Who asked first is looked at first, and who has hung up
  by then is not looked at. A right one, or ten minutes without a wrong one, and it is forgotten. An IPv6 address is its network of 64 bits,
  wherever addresses are counted. 256 are kept.
- **One that was wrong already is not counted again** (of each address the last eight are known, by their digests): a panel that was left with an
  old password tries it for ever, from the machine that the admin comes from too. The two were one queue, and the admin did not get to its end.
- **All strangers together have ten wrong ones a second**, and then nobody's password is looked at until that second is over: a network of 48 bits
  is 65536 of 64. An admin waits those seconds too while somebody tries that.
- The comparison takes as long whatever is right of it. The log says who was let in, and - once a second at the most, with how many
  it left out - who was wrong and who was put out; never the password.
- **Who has not given it** has ten seconds from the answer to its last try (at a shut door it waits for that as long as it takes), and may send vanilla's 1460 bytes a packet. Who has may stay, and send a line of 32500.
- **32 connections.** When one more comes, one goes that has not given the password: the oldest from the address that has the most of those, and the log says so. If all
  have given it, the new one is turned away.
- **64 lines** are on their way at the most, those of connections that have gone among them; each connection has one at a time, and what it sends
  behind it is not read before that is answered. Of an answer 4 MiB are kept.

## The query

`QueryThreadGs4`, the fields in its order; "SMP", "MINECRAFT" and "plugins" with nothing behind it are vanilla's. The long answer is kept for five
seconds and given to everybody with their own ident; the short one says what is. The names come from the hub (`Hub::tell_names`), once a pass
in which somebody came or went, and only while the query is open.

**Nobody is answered at an address where a token was not read**, but with the token: fourteen bytes at the most for seven. A token is what a secret
of this start makes of the address, the port and the half minute (`query::Tokens`): none is kept, so there is no table to fill, and one is good for
thirty seconds at least and sixty at the most.

**Twenty long answers a second**, for all who ask together; the rest are not answered. A token says that somebody is there, and not that it means
well: fifteen bytes would be answered with eight thousand over the line that five hundred play by. "hostip" without a `server-ip` is what the
machine's name stands for; it is looked for by a thread that nobody waits for, and is "0.0.0.0" until it is known.

## Stopping

`RemoteConsole` is stopped when the games and the hub have ended: what was answered - `/stop` among it - is sent and read before the connection
is closed, within half a second. A line that nobody has answered by then is not waited for. **No line that was not done is answered with nothing**, which is what is said of one
that was: what the game had not come to when it left its loop, what comes behind that (`Game::say_too_late`) and a search for a place are answered "The server stops,
and this is not done".
What the hub had not taken yet has no answer: its connection is closed.

## A game that hangs

A line that has to be done in a dimension that does not tick waits for it ten seconds, as a line of anybody's does, and is then answered "That dimension does not tick:
no command is run there" (`command-execution.md`, "Who does not answer").

## Where this differs from vanilla

- A packet in two pieces, and two in one, are read; vanilla reads once a packet and hangs up on both. So does a line of more than 1446 bytes there.
- An answer is never cut through a letter: vanilla sends a '?' for each half. (Of one message a mebi of letters is said, as in vanilla: `text::Text::plain`. An answer is as
  many messages as there are.)
- Each connection's answer is its own. (Vanilla has one buffer for all: two lines at once may read one another's.)
- The door, above.
- A query's token runs out (vanilla means to and compares two different clocks: `RequestChallenge.before`), the ident is the question's own and any
  four bytes (vanilla: the handshake's, through a `String`, which spoils what is no UTF-8), and a question too short to have one is not answered.
- Of the long answers of a query twenty a second are given.
- Of so many players that their names do not fit a datagram the first are named; vanilla answers nothing.

## Compared by

Reading the jar. The vanilla server of the probes has no RCON (its `server.properties` is not to be touched). Unit suites `Rcon`, `Query`,
`RemoteConsole`, `RemoteConsoleSettings`; scenarios `rcon_*`, whose client is written out by hand.
