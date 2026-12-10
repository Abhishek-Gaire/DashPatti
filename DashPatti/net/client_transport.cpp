// net/client_transport.cpp — non-blocking client TCP for native clients (#29).
#include "client_transport.hpp"

#include <chrono>
#include <utility>

#include "wire.hpp"  // encodeFrame/decodeFrames/kMaxFrameBytes/pingMessage

namespace dash {

ClientTransport::ClientTransport(std::string host, int port)
    : host_(std::move(host)), port_(port) {}

ClientTransport::~ClientTransport() {
    stop();
}

bool ClientTransport::start() {
    bool expected = false;
    if (!running_.compare_exchange_strong(expected, true)) return false;
    thread_ = std::thread([this] { run(); });
    return true;
}

void ClientTransport::stop() {
    running_.store(false);
    if (thread_.joinable()) thread_.join();
    const sock::handle fd = fd_.exchange(sock::invalid);
    if (sock::valid(fd)) sock::closeSocket(fd);
}

bool ClientTransport::send(const std::string& msg) {
    const std::string payload = msg;
    if (payload.size() > kMaxFrameBytes) return false;

    {
        std::lock_guard<std::mutex> lock(outMutex_);
        outBuf_ += encodeFrame(payload);
    }
    return connected_.load();  // best effort; #37 owns drop/rejoin semantics
}

std::vector<TransportEvent> ClientTransport::drainEvents() {
    std::vector<TransportEvent> out;
    std::lock_guard<std::mutex> lock(eventMutex_);
    out.reserve(events_.size());
    for (auto& event : events_) out.push_back(std::move(event));
    events_.clear();
    return out;
}

void ClientTransport::queueEvent(TransportEvent event) {
    std::lock_guard<std::mutex> lock(eventMutex_);
    events_.push_back(std::move(event));
}

void ClientTransport::queueHeartbeat() {
    const std::string payload = pingMessage();
    std::lock_guard<std::mutex> lock(outMutex_);
    outBuf_ += encodeFrame(payload);
}

sock::handle ClientTransport::openSocket() {
    sock::ensureInit();
    addrinfo hints{};
    hints.ai_family = AF_INET;
    hints.ai_socktype = SOCK_STREAM;
    addrinfo* res = nullptr;
    const std::string service = std::to_string(port_);
    if (::getaddrinfo(host_.c_str(), service.c_str(), &hints, &res) != 0 || !res)
        return sock::invalid;

    sock::handle fd = ::socket(res->ai_family, res->ai_socktype, res->ai_protocol);
    if (!sock::valid(fd)) {
        ::freeaddrinfo(res);
        return sock::invalid;
    }
    sock::setNoSigPipe(fd);
    sock::setNonBlocking(fd);

    int rc = ::connect(fd, res->ai_addr, static_cast<sock::length>(res->ai_addrlen));
    ::freeaddrinfo(res);

    if (rc < 0 && sock::inProgress(sock::lastError())) {
        sock::pollfd_t pfd{};
        pfd.fd = fd;
        pfd.events = POLLOUT;
        const int pr = sock::poll(&pfd, 1, kConnectTimeoutMs);
        if (pr <= 0) {  // timeout or poll error
            sock::closeSocket(fd);
            return sock::invalid;
        }
        int soError = 0;
        sock::length len = sizeof soError;
        if (::getsockopt(fd, SOL_SOCKET, SO_ERROR, reinterpret_cast<char*>(&soError), &len) < 0 || soError != 0) {
            sock::closeSocket(fd);
            return sock::invalid;
        }
        rc = 0;
    }
    if (rc < 0) {
        sock::closeSocket(fd);
        return sock::invalid;
    }
    return fd;
}

bool ClientTransport::recvAvailable(sock::handle fd, std::string& inBuf) {
    char buf[4096];
    while (true) {
        const auto n = ::recv(fd, buf, static_cast<sock::buffer_size>(sizeof buf), 0);
        if (n > 0) {
            inBuf.append(buf, static_cast<std::size_t>(n));
            continue;
        }
        if (n == 0) return false;  // peer closed cleanly
        const int e = sock::lastError();
        if (sock::interrupted(e)) continue;
        if (sock::wouldBlock(e)) return true;
        return false;
    }
}

void ClientTransport::flushOut(sock::handle fd) {
    std::lock_guard<std::mutex> lock(outMutex_);
    while (!outBuf_.empty()) {
        const auto n = ::send(fd, outBuf_.data(),
                              static_cast<sock::buffer_size>(outBuf_.size()), sock::sendFlags());
        if (n > 0) {
            outBuf_.erase(0, static_cast<std::size_t>(n));
            continue;
        }
        if (n < 0 && sock::interrupted(sock::lastError())) continue;
        return;  // would-block: poll() will call us again; real error ends the loop
    }
}

bool ClientTransport::decodeInto(std::string& inBuf) {
    std::vector<std::string> frames;
    while (true) {
        const FrameStatus status = decodeFrames(inBuf, frames);
        if (status == FrameStatus::Error) return false;  // malformed/oversized frame
        if (status == FrameStatus::NeedMore) break;
    }
    for (auto& frame : frames)
        queueEvent({TransportEventKind::Message, kHostPeer, std::move(frame)});
    return true;
}

void ClientTransport::run() {
    const sock::handle fd = openSocket();
    if (!sock::valid(fd)) {
        connected_.store(false);
        if (running_.load())
            queueEvent({TransportEventKind::Disconnected, kHostPeer, ""});
        running_.store(false);
        return;
    }

    fd_.store(fd);
    connected_.store(true);
    if (running_.load())
        queueEvent({TransportEventKind::Connected, kHostPeer, ""});

    std::string inBuf;
    using Clock = std::chrono::steady_clock;
    auto lastRx = Clock::now();
    auto lastTx = lastRx;
    while (running_.load()) {
        bool haveOut = false;
        {
            std::lock_guard<std::mutex> lock(outMutex_);
            haveOut = !outBuf_.empty();
        }

        sock::pollfd_t pfd{};
        pfd.fd = fd;
        pfd.events = POLLIN | (haveOut ? POLLOUT : 0);
        const int rc = sock::poll(&pfd, 1, kPollTimeoutMs);
        if (!running_.load()) break;
        if (rc < 0) {
            if (sock::interrupted(sock::lastError())) continue;
            break;
        }
        if (rc > 0) {
            if (pfd.revents & (POLLERR | POLLHUP | POLLNVAL)) break;
            if (pfd.revents & POLLIN) {
                if (!recvAvailable(fd, inBuf)) break;
                if (!decodeInto(inBuf)) break;
                lastRx = Clock::now();  // any frame, including a pong, counts
            }
            if (pfd.revents & POLLOUT) flushOut(fd);
        }

        // #41: proactively ping so a half-open Wi-Fi/TCP link is detected even
        // when the host sends no game events; drop it if nothing comes back.
        const auto now = Clock::now();
        if (now - lastTx >= std::chrono::milliseconds(kHeartbeatMs)) {
            queueHeartbeat();
            flushOut(fd);
            lastTx = now;
        }
        if (now - lastRx >= std::chrono::milliseconds(kStaleMs)) break;
    }

    connected_.store(false);
    // An intentional stop() means the app is going away; don't queue a fake
    // disconnect for a render loop that no longer exists.
    if (running_.load())
        queueEvent({TransportEventKind::Disconnected, kHostPeer, ""});
    running_.store(false);
}

}  // namespace dash
