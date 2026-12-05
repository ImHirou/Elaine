// SPDX-License-Identifier: GPL-3.0-or-later
// Included inside class Reactor (reactor.hpp): what the completion-port backend keeps and does.
// The system's types stay out of the header: a handle is a pointer, a socket an integer.
enum Op : u32 { kAccept = 1, kRecv, kSend };
struct Pending;  // an operation in flight: the system's OVERLAPPED, and what it is for

void arm_accept();
void on_accept(bool failed);
void on_recv(Conn& c, int res);
void fail(Pending& p);  // an operation that could not be started completes as one that failed

void* port_ = nullptr;  // the completion port: every socket's operations end here
base::Socket listen_ = base::kNoSocket;
base::Socket accepting_ = base::kNoSocket;  // what the AcceptEx in flight will connect
bool v6_ = false;
bool accept_armed_ = false;
bool started_ = false;    // WSAStartup
u32 in_flight_ = 0;       // operations the system has not reported back yet
Pending* ops_ = nullptr;  // a receive and a send per slot, then the accept
u8* recv_mem_ = nullptr;  // a receive buffer per slot (cfg_.recv_buf_size bytes)
u8* accept_mem_ = nullptr;
std::vector<u32> rearm_;  // receives to start again once this pass has handled its completions
