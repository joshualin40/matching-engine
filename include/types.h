#pragma once

#include <cstdint>
#include <list>
#include <print> 
#include <memory_resource> 
#include <variant> 
#include <vector> 
#include <map> 
#include <utility> 

namespace me
{
    using OrderId = uint64_t;
    using UserId = uint64_t;
    using Price = int64_t;
    using Quantity = uint64_t;

    constexpr Quantity ORDER_CAPACITY = 1'000'000;

    enum class Side : std::uint8_t
    {
        BUY,
        SELL,
        COUNT
    };

    enum class OrderType : std::uint8_t
    {
        LIMIT,
        MARKET,
        COUNT
    };

    enum class RejectReason
    { // enum for reasons an incoming Order may be rejected
        POOLFULL,
        ZEROQUANTITY,
        DUPLICATEID,
        NOLIQUIDITY,
        QUANTITYOVERFLOW,
        INVALIDORDER,
        ORDERNOTFOUND,
        TRADEBUFFERNOTEMPTY, 
        COUNT
    };

    struct Order
    {
        OrderId id{};
        Price price{};
        Quantity quantity{};
        Side side{};
        OrderType type{};
        Order *next = nullptr;
        Order *prev = nullptr;

        bool validate() const {
            if (std::to_underlying(side) >= std::to_underlying(Side::COUNT) ||
                std::to_underlying(type) >= std::to_underlying(OrderType::COUNT))
                    return false; 
            
            return true; 
        }
    };

    struct Trade
    {
        OrderId buyerid{};
        OrderId sellerid{};
        Price price{};
        Quantity quantity{};
    };

    struct PriceLevel
    {
        Order *head{nullptr};
        Order *tail{nullptr};
        Quantity total_quantity{};

        void append(Order* order)
        {
            if (std::numeric_limits<Quantity>::max() - total_quantity < order->quantity)
                throw std::runtime_error("Incoming Order too large"); 
            order->next = nullptr; 
            order->prev = nullptr; // clear previous links

            total_quantity += order->quantity;
            if (isEmpty())
            {
                head = order;
                tail = order;
                return;
            }
            tail->next = order;
            order->prev = tail;
            tail = order;
        }

        void remove(Order* order)
        { // precondition: order is in price level
            if (!order)
                return;
            total_quantity -= order->quantity;
            
            if (order == head && order == tail) // Only one order in the list
            {
                head = nullptr; 
                tail = nullptr;
                return;
            }

            if (order == head)
            {
                head = order->next;
                order->next = nullptr;
                order->prev = nullptr; 
                if (head)
                    head->prev = nullptr;
                return;
            }

            if (order == tail)
            {
                tail = order->prev;
                order->prev = nullptr;
                order->next = nullptr; 
                if (tail)
                    tail->next = nullptr;
                return;
            }

            // Order is in the middle
            if (order->prev)
                order->prev->next = order->next;
            if (order->next)
                order->next->prev = order->prev;
            
            // remove order links
            order->prev = nullptr; 
            order->next = nullptr; 
        }

        bool validate() const
        {
            if ((head && !tail) || (!head && tail))
                return false;
            if (!head) 
                return (total_quantity == 0);
            if (head->prev != nullptr || tail->next != nullptr)
                return false;

            Order *fast = head;
            Order *slow = head;
            while (fast && fast->next)
            {
                slow = slow->next;
                fast = fast->next->next;
                if (fast == slow)
                    return false; // cycle exists
            }

            Order *curr = head;     
            Price headprice = head->price;         
            Quantity quantity_ = curr->quantity; 
            while (curr->next)
            {
                quantity_ += curr->next->quantity;
                if (curr->next->prev != curr)
                    return false;
                curr = curr->next;
                if (curr->price != headprice)
                    return false; 
            }
            if (quantity_ != total_quantity)
                return false;

            return true;
        }

        bool isEmpty() const { return head == nullptr; }
    };

    struct SideCompare {
        Side side; 
        bool operator()(Price a, Price b) const {
            if (side == Side::BUY)
                return a > b; 
            else 
                return a < b; 
        }
    }; 

    struct BookSide {
        BookSide(Side side_, std::pmr::memory_resource* nodes) : side(side_), levels(SideCompare{side_}, nodes) {}
        Side side; 
        std::pmr::map<Price, PriceLevel, SideCompare> levels; 
    }; 

    enum class Action : std::uint8_t {
        ADD,
        CANCEL,
        MODIFY,
        CLEAR,
        COUNT
    };

    struct OrderEvent {
        Action action;
        Order order; // ADD: the order to add. CANCEL: order.id. MODIFY: id, new price, new quantity.
    };

    struct TradeEvent {
        Action action; // action that produced the TradeEvent
        std::variant<std::monostate, bool, std::vector<Trade>, RejectReason> event; 
    }; 
};
