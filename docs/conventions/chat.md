# Chat

Whatever reaches a client's chat leaves through `server/chat.cpp`. A player's words go out by
`broadcast_chat` / `send_chat`, and nothing else sends `player_chat`: its first field is a count per recipient
that the client checks, kept in `deliver_chat`. The server's own words go out by `system_message` /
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
