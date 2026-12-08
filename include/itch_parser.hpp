#pragma once

#include <cstddef>
#include <cstdint>
#include <cstring>
#include <optional>
#include <span>
#include "limit_order_book.hpp"

namespace lob {

enum class MsgType : char {
    AddOrder    = 'A',
    CancelOrder = 'X',
    ExecuteOrder = 'E'
};

// Normalized internal event pushed across the SPSC queue to the LOB thread
struct EngineEvent {
    MsgType type;
    Side side;
    OrderId order_id;
    Price price;
    Quantity quantity;
};

#pragma pack(push, 1)
struct WireAddOrder {
    char msg_type;          // 'A'
    std::uint64_t order_id; // Big-endian
    char side;              // 'B' or 'S'
    std::uint32_t quantity; // Big-endian
    std::int64_t price;     // Big-endian
};

struct WireCancelOrder {
    char msg_type;          // 'X'
    std::uint64_t order_id; // Big-endian
};
#pragma pack(pop)

static_assert(sizeof(WireAddOrder) == 22, "WireAddOrder must be tightly packed to 22 bytes");
static_assert(sizeof(WireCancelOrder) == 9, "WireCancelOrder must be tightly packed to 9 bytes");

class BinaryFeedParser {
public:
    // Parses one message from the front of `buf`, advancing the span on success
    [[nodiscard]] static std::optional<EngineEvent> parse_next(std::span<const std::byte>& buf) noexcept {
        if (buf.empty()) [[unlikely]] {
            return std::nullopt;
        }

        const char type = static_cast<char>(buf[0]);

        if (type == static_cast<char>(MsgType::AddOrder)) {
            if (buf.size() < sizeof(WireAddOrder)) [[unlikely]] {
                return std::nullopt; // Incomplete packet fragment
            }

            WireAddOrder raw{};
            std::memcpy(&raw, buf.data(), sizeof(WireAddOrder));
            buf = buf.subspan(sizeof(WireAddOrder));

            EngineEvent ev{};
            ev.type = MsgType::AddOrder;
            ev.order_id = __builtin_bswap64(raw.order_id);
            ev.side = (raw.side == 'B') ? Side::Buy : Side::Sell;
            ev.quantity = __builtin_bswap32(raw.quantity);
            ev.price = static_cast<Price>(__builtin_bswap64(static_cast<std::uint64_t>(raw.price)));
            return ev;
        }

        if (type == static_cast<char>(MsgType::CancelOrder)) {
            if (buf.size() < sizeof(WireCancelOrder)) [[unlikely]] {
                return std::nullopt;
            }

            WireCancelOrder raw{};
            std::memcpy(&raw, buf.data(), sizeof(WireCancelOrder));
            buf = buf.subspan(sizeof(WireCancelOrder));

            EngineEvent ev{};
            ev.type = MsgType::CancelOrder;
            ev.side = Side::Buy;
            ev.order_id = __builtin_bswap64(raw.order_id);
            ev.price = 0;
            ev.quantity = 0;
            return ev;
        }

        return std::nullopt; // Unknown message type
    }
};

} // namespace lob
