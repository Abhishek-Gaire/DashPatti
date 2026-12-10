// net/tcp_transport.cpp — non-blocking TCP framing for native clients (#36/#29).
#include "tcp_transport.hpp"

#include <algorithm>
#include <cstdio>
#include <utility>

#include "wire.hpp"  // encodeFrame/decodeFrames

namespace dash {

TcpTransport::TcpTransport(int port, std::function<PeerId()> allocate)
    : port_(port), allocate_(std::move(allocate)) {}

bool TcpTransport::start() {
    sock::ensureInit();
    listenFd_ = ::socket(AF_INET, SOCK_STREAM, 0);
    if (!sock::valid(listenFd_)) return false;
    int one = 1;
    ::setsockopt(listenFd_, SOL_SOCKET, SO_REUSEADDR, reinterpret_cast<const char*>(&one), sizeof one);
    sock::setNoSigPipe(listenFd_);

    sockaddr_in addr{};
    addr.sin_family = AF_INET;
    addr.sin_addr.s_addr = htonl(INADDR_ANY);
    addr.sin_port = htons(static_cast<uint16_t>(port_));
    if (::bind(listenFd_, reinterpret_cast<sockaddr*>(&addr), static_cast<sock::length>(sizeof addr)) < 0) {
        sock::closeSocket(listenFd_);
        listenFd_ = sock::invalid;
        return false;
    }
    if (::listen(listenFd_, 16) < 0) {
        sock::closeSocket(listenFd_);
        listenFd_ = sock::invalid;
        return false;
    }
    sock::setNonBlocking(listenFd_);
    return true;
}

void TcpTransport::stop() {
    for (auto& c : conns_) closeConn(c);  // notifies Disconnected per client
    conns_.clear();
    if (sock::valid(listenFd_)) {
        sock::closeSocket(listenFd_);
        listenFd_ = sock::invalid;
    }
}

int TcpTransport::boundPort() const {
    if (!sock::valid(listenFd_)) return 0;
    sockaddr_in addr{};
    sock::length len = sizeof addr;
    if (::getsockname(listenFd_, reinterpret_cast<sockaddr*>(&addr), &len) < 0)
        return 0;
    return ntohs(addr.sin_port);
}

void TcpTransport::acceptNew() {
    while (true) {
        sock::handle fd = ::accept(listenFd_, nullptr, nullptr);
        if (!sock::valid(fd)) return;
        sock::setNonBlocking(fd);
        sock::setNoSigPipe(fd);
        Conn c;
        c.fd = fd;
        c.peer = allocate_ ? allocate_() : static_cast<PeerId>(conns_.size() + 1);
        conns_.push_back(std::move(c));
        notify({TransportEventKind::Connected, conns_.back().peer, ""});
    }
}

TcpTransport::Conn* TcpTransport::find(PeerId peer) {
    for (auto& c : conns_)
        if (!c.dead && c.peer == peer) return &c;
    return nullptr;
}

void TcpTransport::flush(Conn& c) {
    while (!c.outBuf.empty()) {
        const auto n = ::send(c.fd, c.outBuf.data(),
                              static_cast<sock::buffer_size>(c.outBuf.size()), sock::sendFlags());
        if (n > 0) {
            c.outBuf.erase(0, static_cast<std::size_t>(n));
            continue;
        }
        const int e = sock::lastError();
        if (n < 0 && sock::wouldBlock(e)) return;
        if (n < 0 && sock::interrupted(e)) continue;
        closeConn(c);
        return;
    }
}

void TcpTransport::closeConn(Conn& c) {
    if (c.dead) return;
    const PeerId peer = c.peer;
    c.dead = true;
    if (sock::valid(c.fd)) sock::closeSocket(c.fd);
    c.fd = sock::invalid;
    notify({TransportEventKind::Disconnected, peer, ""});
}

void TcpTransport::onReadable() {
    acceptNew();  // listening socket became readable
}

void TcpTransport::readConn(Conn& c) {
    char buf[4096];
    while (true) {
        const auto n = ::recv(c.fd, buf, static_cast<sock::buffer_size>(sizeof buf), 0);
        if (n > 0) {
            c.inBuf.append(buf, static_cast<std::size_t>(n));
            continue;
        }
        const int e = sock::lastError();
        if (n == 0) { closeConn(c); return; }
        if (sock::wouldBlock(e)) break;
        if (sock::interrupted(e)) continue;
        closeConn(c);
        return;
    }
    if (c.dead) return;

    std::vector<std::string> frames;
    while (true) {
        FrameStatus st = decodeFrames(c.inBuf, frames);
        if (st == FrameStatus::Error) { closeConn(c); return; }
        if (st == FrameStatus::NeedMore) break;
    }
    for (const auto& frame : frames)
        notify({TransportEventKind::Message, c.peer, frame});
}

void TcpTransport::onWritable() {
    for (auto& c : conns_)
        if (!c.dead && !c.outBuf.empty()) flush(c);
}

bool TcpTransport::poll(int timeoutMs) {
    std::vector<sock::pollfd_t> pfds;
    std::vector<int> owner;  // conn index, -1 = listener
    if (sock::valid(listenFd_)) {
        sock::pollfd_t pfd{};
        pfd.fd = listenFd_;
        pfd.events = POLLIN;
        pfds.push_back(pfd);
        owner.push_back(-1);
    }
    for (size_t i = 0; i < conns_.size(); ++i) {
        const Conn& c = conns_[i];
        if (c.dead || !sock::valid(c.fd)) continue;
        sock::pollfd_t pfd{};
        pfd.fd = c.fd;
        pfd.events = static_cast<short>(POLLIN | (c.outBuf.empty() ? 0 : POLLOUT));
        pfds.push_back(pfd);
        owner.push_back(static_cast<int>(i));
    }
    if (pfds.empty()) return true;
    const int rc = sock::poll(pfds.data(), static_cast<unsigned long>(pfds.size()), timeoutMs);
    if (rc <= 0) return rc == 0;
    for (size_t i = 0; i < pfds.size(); ++i) {
        if (pfds[i].revents == 0) continue;
        if (owner[i] < 0) {
            if (pfds[i].revents & POLLIN) acceptNew();
            continue;
        }
        Conn& c = conns_[static_cast<size_t>(owner[i])];
        if (pfds[i].revents & (POLLERR | POLLHUP | POLLNVAL)) { closeConn(c); continue; }
        if (pfds[i].revents & POLLIN) readConn(c);
        if (!c.dead && (pfds[i].revents & POLLOUT)) flush(c);
    }
    return true;
}

bool TcpTransport::send(PeerId peer, const std::string& msg) {
    Conn* c = find(peer);
    if (!c) return false;
    c->outBuf += encodeFrame(msg);
    flush(*c);  // best effort; select()/onWritable() retries the remainder
    return true;
}

void TcpTransport::broadcast(const std::string& msg) {
    const std::string frame = encodeFrame(msg);
    for (auto& c : conns_) {
        if (c.dead) continue;
        c.outBuf += frame;
        flush(c);
    }
}

void TcpTransport::close(PeerId peer) {
    if (Conn* c = find(peer)) closeConn(*c);
}

std::size_t TcpTransport::peerCount() const {
    std::size_t n = 0;
    for (const auto& c : conns_)
        if (!c.dead) ++n;
    return n;
}

void TcpTransport::reap() {
    conns_.erase(std::remove_if(conns_.begin(), conns_.end(),
                                [](const Conn& c) { return c.dead; }),
                 conns_.end());
}

}  // namespace dash
