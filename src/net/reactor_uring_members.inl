// SPDX-License-Identifier: GPL-3.0-or-later
// Included inside class Reactor (reactor.hpp): what the io_uring backend keeps and does.
enum Op : u64 { kAccept = 1, kRecv, kSend, kWake, kProvide, kCancel };
static u64 tag(Op op, const Conn& c) {
    return (static_cast<u64>(op) << 56) | (static_cast<u64>(c.gen & 0xFFFFFF) << 32) | c.slot;
}

io_uring_sqe* sqe();
void arm_accept();
void arm_wake();
void on_accept(int res, u32 flags);
void on_recv(Conn& c, io_uring_cqe* cqe);
void return_buf(u32 bid);

int listen_fd_ = -1;
int wake_fd_ = -1;
u64 wake_val_ = 0;
io_uring ring_{};
bool ring_ok_ = false;
io_uring_buf_ring* br_ = nullptr;  // null on a kernel without one: buffers go back by IORING_OP_PROVIDE_BUFFERS
u8* recv_mem_ = nullptr;
u32 br_pending_ = 0;  // buffers re-added but not yet advanced
bool accept_armed_ = false;
std::vector<u32> rearm_;  // recv to re-arm after buffers are returned (-ENOBUFS)
