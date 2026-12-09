#pragma once

#include <arpa/inet.h>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <fcntl.h>
#include <netinet/in.h>
#include <span>
#include <stdexcept>
#include <string>
#include <sys/epoll.h>
#include <sys/socket.h>
#include <unistd.h>

namespace lob {

class EpollUdpReceiver {
public:
    EpollUdpReceiver(const std::string& bind_ip, std::uint16_t port, int rcvbuf_bytes = 4 * 1024 * 1024) {
        sock_fd_ = ::socket(AF_INET, SOCK_DGRAM, 0);
        if (sock_fd_ < 0) {
            throw std::runtime_error("Failed to create UDP socket");
        }

        // Allow fast restart on the same port without TIME_WAIT issues
        int reuse = 1;
        ::setsockopt(sock_fd_, SOL_SOCKET, SO_REUSEADDR, &reuse, sizeof(reuse));

        // Enlarge kernel socket receive buffer to absorb microbursts without packet drops
        ::setsockopt(sock_fd_, SOL_SOCKET, SO_RCVBUF, &rcvbuf_bytes, sizeof(rcvbuf_bytes));

        // Set socket to non-blocking mode for edge-triggered epoll
        const int flags = ::fcntl(sock_fd_, F_GETFL, 0);
        if (flags < 0 || ::fcntl(sock_fd_, F_SETFL, flags | O_NONBLOCK) < 0) {
            cleanup();
            throw std::runtime_error("Failed to set O_NONBLOCK on UDP socket");
        }

        sockaddr_in addr{};
        addr.sin_family = AF_INET;
        addr.sin_port = htons(port);
        if (::inet_pton(AF_INET, bind_ip.c_str(), &addr.sin_addr) <= 0) {
            cleanup();
            throw std::runtime_error("Invalid bind IP address: " + bind_ip);
        }

        if (::bind(sock_fd_, reinterpret_cast<const sockaddr*>(&addr), sizeof(addr)) < 0) {
            cleanup();
            throw std::runtime_error("Failed to bind UDP socket to " + bind_ip + ":" + std::to_string(port));
        }

        epoll_fd_ = ::epoll_create1(0);
        if (epoll_fd_ < 0) {
            cleanup();
            throw std::runtime_error("Failed to create epoll instance");
        }

        epoll_event ev{};
        ev.events = EPOLLIN | EPOLLET; // Edge-triggered read readiness
        ev.data.fd = sock_fd_;
        if (::epoll_ctl(epoll_fd_, EPOLL_CTL_ADD, sock_fd_, &ev) < 0) {
            cleanup();
            throw std::runtime_error("Failed to register socket with epoll");
        }
    }

    ~EpollUdpReceiver() noexcept {
        cleanup();
    }

    EpollUdpReceiver(const EpollUdpReceiver&) = delete;
    EpollUdpReceiver& operator=(const EpollUdpReceiver&) = delete;

    // Polls epoll (timeout_ms = 0 for non-blocking busy-spin) and invokes callback on every datagram
    template <typename PacketHandler>
    std::size_t poll_packets(PacketHandler&& on_packet, int timeout_ms = 0) noexcept {
        epoll_event events[8];
        const int n = ::epoll_wait(epoll_fd_, events, 8, timeout_ms);
        if (n <= 0) {
            return 0;
        }

        std::size_t packets_read = 0;
        // Under EPOLLET, we MUST drain recvfrom until EAGAIN/EWOULDBLOCK
        while (true) {
            const ssize_t bytes = ::recvfrom(sock_fd_, rx_buf_, sizeof(rx_buf_), 0, nullptr, nullptr);
            if (bytes <= 0) {
                break; // EAGAIN / EWOULDBLOCK: kernel socket buffer completely drained
            }
            on_packet(std::span<const std::byte>(rx_buf_, static_cast<std::size_t>(bytes)));
            ++packets_read;
        }
        return packets_read;
    }

    [[nodiscard]] int socket_fd() const noexcept { return sock_fd_; }

private:
    void cleanup() noexcept {
        if (epoll_fd_ >= 0) {
            ::close(epoll_fd_);
            epoll_fd_ = -1;
        }
        if (sock_fd_ >= 0) {
            ::close(sock_fd_);
            sock_fd_ = -1;
        }
    }

    int sock_fd_{-1};
    int epoll_fd_{-1};
    alignas(64) std::byte rx_buf_[2048]{};
};

} // namespace lob
