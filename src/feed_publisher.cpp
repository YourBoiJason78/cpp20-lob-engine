#include <arpa/inet.h>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <netinet/in.h>
#include <sys/socket.h>
#include <thread>
#include <unistd.h>
#include "itch_parser.hpp"

int main(int argc, char** argv) {
    const std::uint16_t port = (argc > 1) ? static_cast<std::uint16_t>(std::atoi(argv[1])) : 19999;
    const std::size_t num_msgs = (argc > 2) ? static_cast<std::size_t>(std::atoll(argv[2])) : 100'000;

    int sock = ::socket(AF_INET, SOCK_DGRAM, 0);
    if (sock < 0) {
        std::perror("socket");
        return 1;
    }

    sockaddr_in dest{};
    dest.sin_family = AF_INET;
    dest.sin_port = htons(port);
    ::inet_pton(AF_INET, "127.0.0.1", &dest.sin_addr);

    std::printf("Publishing %zu packed binary ITCH messages to 127.0.0.1:%u...\n", num_msgs, port);

    for (std::size_t i = 1; i <= num_msgs; ++i) {
        const char side = (i % 2 == 0) ? 'B' : 'S';
        const std::int64_t price = (side == 'B')
            ? (49995 + static_cast<std::int64_t>(i % 10))
            : (50000 + static_cast<std::int64_t>(i % 10));

        lob::WireAddOrder msg{};
        msg.msg_type = 'A';
        msg.order_id = __builtin_bswap64(i);
        msg.side = side;
        msg.quantity = __builtin_bswap32((i % 5 == 0) ? 80 : 10);
        msg.price = static_cast<std::int64_t>(__builtin_bswap64(static_cast<std::uint64_t>(price)));

        ::sendto(sock, &msg, sizeof(msg), 0, reinterpret_cast<const sockaddr*>(&dest), sizeof(dest));

        if (i % 64 == 0) {
            std::this_thread::sleep_for(std::chrono::microseconds(5));
        }
    }

    ::close(sock);
    std::printf("Done publishing %zu messages.\n", num_msgs);
    return 0;
}
