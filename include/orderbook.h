#pragma once

#include <map>
#include <functional>
#include <unordered_map> 
#include <optional> 
#include <vector> 
#include <algorithm>
#include <print>
#include <expected> 
#include <memory> 
#include <memory_resource>
#include <bit> 

#include "types.h"
#include "memory_pool.h"

namespace me {
    class Orderbook {
        public:
            Orderbook() {
                lookup.reserve(ORDER_CAPACITY); 
            }

            std::expected<void, RejectReason> addOrder(Order order, std::vector<Trade>& trades) {
                if (!trades.empty()) 
                    return std::unexpected(RejectReason::TRADEBUFFERNOTEMPTY); 
                if (order.quantity == 0) 
                    return std::unexpected(RejectReason::ZEROQUANTITY);  
                if (!order.validate())
                    return std::unexpected(RejectReason::INVALIDORDER); 
                if (lookup.contains(order.id)) 
                    return std::unexpected(RejectReason::DUPLICATEID); 
                
                BookSide& sameSide = order.side == Side::BUY ? bids : asks; 
                BookSide& oppositeSide = order.side == Side::BUY ? asks : bids; 
            
                if (order.type == OrderType::LIMIT && sameSide.levels.contains(order.price) && 
                    std::numeric_limits<Quantity>::max() - sameSide.levels[order.price].total_quantity < order.quantity)
                        return std::unexpected(RejectReason::QUANTITYOVERFLOW); 
                if (oppositeSide.levels.empty() && order.type == OrderType::MARKET)
                    return std::unexpected(RejectReason::NOLIQUIDITY);

                match(order, trades);

                if (trades.empty() && pool.isFull()) 
                    return std::unexpected(RejectReason::POOLFULL);

                if (order.quantity == 0 || order.type == OrderType::MARKET) // no order to rest
                    return {}; 
                else restOrder(order); 

                return {}; 
            }

            std::expected<std::vector<Trade>, RejectReason> addOrder(Order order) { 
                std::vector<Trade> trades; 
                if (auto result = addOrder(order, trades); !result)
                    return std::unexpected(result.error());

                return trades; 
            }
            
            bool cancelOrder(const OrderId orderid) { 
                auto it = lookup.find(orderid); 
                if (it != lookup.end()) {
                    Order* orderptr = it->second; 

                    BookSide& sameSide = orderptr->side == Side::BUY ? bids : asks; 
                    auto levelIt = sameSide.levels.find(orderptr->price); 
                    levelIt->second.remove(orderptr);
                    if (levelIt->second.isEmpty()) 
                        sameSide.levels.erase(levelIt); 

                    lookup.erase(orderid); 
                    pool.deallocate(orderptr); 
                    return true; 
                }
                
                return false; 
            }
            
            std::expected<void, RejectReason> modifyOrder(const OrderId orderid, Price new_price, Quantity new_quantity, std::vector<Trade>& trades) { // change order's price and/or size    
                auto it = lookup.find(orderid); 
                if (it == lookup.end())
                    return std::unexpected(RejectReason::ORDERNOTFOUND);

                Side orderside = it->second->side;
                OrderType ordertype = it->second->type;  
                Order modifiedOrder = Order{orderid, new_price, new_quantity, orderside, ordertype}; 

                if (modifiedOrder.quantity == 0)
                    return std::unexpected(RejectReason::ZEROQUANTITY);
                if (!modifiedOrder.validate())
                    return std::unexpected(RejectReason::INVALIDORDER); 
                if (modifiedOrder.price == it->second->price && modifiedOrder.quantity == it->second->quantity) // nothing to modify
                    return {}; 
                
                BookSide& same_side = orderside == Side::BUY ? bids : asks;
                auto new_level = same_side.levels.find(new_price);  
                if (new_level != same_side.levels.end() && std::numeric_limits<Quantity>::max() - new_level->second.total_quantity < new_quantity)
                    return std::unexpected(RejectReason::QUANTITYOVERFLOW); 

                cancelOrder(orderid);
                addOrder(modifiedOrder, trades);

                return {}; 
            }

            bool modifyOrder(const OrderId orderid, Price new_price, Quantity new_quantity) { // old modifyOrder so tests still pass  
                std::vector<Trade> trades; 
                auto res = modifyOrder(orderid, new_price, new_quantity, trades); 

                return res.has_value(); 
            }

            void clear() {
                for (auto it = lookup.begin(); it != lookup.end(); ) {
                    OrderId id = (it++)->first;
                    cancelOrder(id);
                }
            }

            std::optional<Price> getBid() const {
                if (bids.levels.empty()) 
                    return std::nullopt; 
                
                return bids.levels.begin()->first;
            }
            std::optional<Price> getAsk() const {
                if (asks.levels.empty()) 
                    return std::nullopt; 
                
                return asks.levels.begin()->first; 
            }

            void getDepth(size_t depth) const {
                std::println("{:>9}", "ASKS");
                auto askStop = std::next(asks.levels.begin(), std::min(depth, asks.levels.size()));
                for (auto it = std::make_reverse_iterator(askStop); it != asks.levels.rend(); ++it)
                    std::println("${}: {}", it->first, it->second.total_quantity);
                std::println("{:>9}", "BIDS");
                auto bidStop = std::next(bids.levels.begin(), std::min(depth, bids.levels.size()));
                for (auto it = bids.levels.begin(); it != bidStop; ++it)
                    std::println("${}: {}", it->first, it->second.total_quantity);
            }

            bool validate() const {
                for (auto it = asks.levels.begin(); it != asks.levels.end(); ++it) if (!(it->second.validate())) return false; 
                for (auto it = bids.levels.begin(); it != bids.levels.end(); ++it) if (!(it->second.validate())) return false; 
                return true; 
            }

        private:
            void match(Order& order, std::vector<Trade>& trades) { 
                Price price = order.price; 
                
                bool isBuy = order.side == Side::BUY; 
                BookSide& oppositeSide = isBuy ? asks : bids; 
                auto canMatch = [&](Price bookPrice) {
                    if (order.type == OrderType::MARKET) return true;
                    return (isBuy) ? (price >= bookPrice) : (price <= bookPrice);
                };
                
                while (!oppositeSide.levels.empty() && canMatch(oppositeSide.levels.begin()->first)) { 
                    PriceLevel& pricelevel = oppositeSide.levels.begin()->second; 
                    Quantity decrement = std::min(order.quantity, pricelevel.head->quantity); 
                    order.quantity -= decrement; 
                    pricelevel.head->quantity -= decrement; 
                    pricelevel.total_quantity -= decrement; // decrement totalquantity of pricelevel here
                    
                
                    trades.emplace_back(
                        isBuy ? order.id : pricelevel.head->id,
                        isBuy ? pricelevel.head->id : order.id,
                        pricelevel.head->price,
                        decrement
                    );
                    
                    if (pricelevel.head->quantity == 0) {
                        lookup.erase(pricelevel.head->id); 
                        Order* filled = pricelevel.head;
                        pricelevel.remove(filled);
                        pool.deallocate(filled);
                    }
                    if (pricelevel.isEmpty()) oppositeSide.levels.erase(oppositeSide.levels.begin()); 
                    if (order.quantity == 0) return; 
                }
            
            }
            
            Order* restOrder(Order order) {
                Order* slot = pool.allocate(); 
                if (slot == nullptr) return nullptr; // not enough space

                std::construct_at(slot, order); 
                BookSide& sameSide = slot->side == Side::BUY ? bids : asks; 
                
                sameSide.levels[slot->price].append(slot); 
            
                lookup[slot->id] = slot; 
                return slot; 
            }
        private: 
            static constexpr std::size_t HASH_NODE = std::bit_ceil(16 + sizeof(std::pair<const OrderId, Order*>));
            static constexpr std::size_t MAP_NODE = std::bit_ceil(32 + sizeof(std::pair<const Price, PriceLevel>));
            static constexpr std::size_t BUCKET = 16;

            MemoryPool<Order, ORDER_CAPACITY> pool; 
            std::pmr::monotonic_buffer_resource buffer{
                ORDER_CAPACITY * (HASH_NODE + MAP_NODE + BUCKET)
            }; 

            std::pmr::unsynchronized_pool_resource nodePool{&buffer}; 

            BookSide asks{Side::SELL, &nodePool};
            BookSide bids{Side::BUY, &nodePool}; 
            
            std::pmr::unordered_map<OrderId, Order*> lookup{&nodePool}; // O(1) lookup
        };
}
