# Chat

Whatever reaches a client's chat leaves through `server/chat.cpp`. A player's words go out by
`broadcast_chat` / `send_chat`, and nothing else sends `player_chat`: its first field is a count per recipient
that the client checks, kept in `deliver_chat`. The server's own words go out by `system_message` /
`broadcast_system`, which ask what the recipient shows (`ChatVisiblity`). A command that says something takes
a `message` argument and `Commands::chat_message`, which decides whose words they are. **What is said to everyone
is said to the server**: `broadcast_chat`, `broadcast_system` and the operators' broadcast tell this game's players
and hand the same to the hub for the other games (`Game::tell_everyone`, a player's words as their parts:
`dimensions.md`, "What everyone hears") - so a new thing for all is written with one of the three, never with a loop
over `players_`, which is one dimension's. New cases go into the
talking part of `tools/vanilla/command_probe.py` before they are called done.
