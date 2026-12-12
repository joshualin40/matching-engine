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

#include "types.h"
#include "memory_pool.h"

namespace me {
    class Orderbook {
        public:
            Orderbook() = default;
            
            std::expected<std::vector<Trade>, RejectReason> addOrder(Order order) { 
                if (order.quantity == 0) 
                    return std::unexpected(RejectReason::ZEROQUANTITY);  
                if (!order.validate())
                    return std::unexpected(RejectReason::INVALIDORDER); 
                if (lookup.contains(order.id)) 
                    return std::unexpected(RejectReason::DUPLICATEID); 

                std::vector<Trade> tradelist; 
                Price price = order.price; 

                // TODO: replace duplicated code with templates 
                if (order.side == Side::BUY) {
                    if (bids.contains(order.price) && std::numeric_limits<Quantity>::max() - bids[order.price].totalquantity < order.quantity)
                        return std::unexpected(RejectReason::QUANTITYOVERFLOW); 
                    if (asks.empty() && order.type == OrderType::MARKET)
                        return std::unexpected(RejectReason::NOLIQUIDITY);

                    tradelist = match(order);

                    if (tradelist.empty() && pool.isFull()) 
                        return std::unexpected(RejectReason::POOLFULL);

                    if (order.quantity == 0 || order.type == OrderType::MARKET) // no order to rest
                        return tradelist; 
                    else restOrder(order); 
                }
                else {
                    if (asks.contains(order.price) && std::numeric_limits<Quantity>::max() - asks[order.price].totalquantity < order.quantity)
                        return std::unexpected(RejectReason::QUANTITYOVERFLOW); 
                    if (bids.empty() && order.type == OrderType::MARKET)
                        return std::unexpected(RejectReason::NOLIQUIDITY); 

                    tradelist = match(order); 

                    if (pool.isFull() && tradelist.empty()) 
                        return std::unexpected(RejectReason::POOLFULL);

                    if (order.quantity == 0 || order.type == OrderType::MARKET)  // no order to rest
                        return tradelist;
                    else restOrder(order); 
                } 
                
                return tradelist; 
            }

            bool cancelOrder(const OrderId orderid) { 
                auto it = lookup.find(orderid); 
                if (it != lookup.end()) {
                    Order* orderptr = it->second; 
                    if (orderptr->side == Side::BUY) {
                        bids[orderptr->price].remove(orderptr);
                        if (bids[orderptr->price].isEmpty()) 
                            bids.erase(orderptr->price); 
                    }
                    else { 
                        asks[orderptr->price].remove(orderptr);
                        if (asks[orderptr->price].isEmpty()) 
                            asks.erase(orderptr->price); 
                    }
                    lookup.erase(orderid); 
                    pool.deallocate(orderptr); 
                    return true; 
                }
                
                return false; 
            }
            
            bool modifyOrder(const OrderId orderid, Price newprice, Quantity newquantity) { // change order's price and/or size    
                auto it = lookup.find(orderid); 
                if (it == lookup.end())
                    return false;
                if (newprice == it->second->price && newquantity == it->second->quantity)
                    return true; 

                Side orderside = it->second->side;
                OrderType ordertype = it->second->type;  

                cancelOrder(orderid);
                auto trades = addOrder(Order{orderid, newprice, newquantity, orderside, ordertype});
                if (!trades.has_value())
                    return false; 

                return true; 
            }

            void clear() {
                for (auto it = lookup.begin(); it != lookup.end(); ) {
                    OrderId id = (it++)->first;
                    cancelOrder(id);
                }
            }

            std::optional<Price> getBid() const {
                if (bids.empty()) 
                    return std::nullopt; 
                
                return bids.begin()->first;
            }
            std::optional<Price> getAsk() const {
                if (asks.empty()) 
                    return std::nullopt; 
                
                return asks.begin()->first; 
            }

            void getDepth(size_t depth) const {
                std::println("{:>9}", "ASKS");
                auto askStop = std::next(asks.begin(), std::min(depth, asks.size()));
                for (auto it = std::make_reverse_iterator(askStop); it != asks.rend(); ++it)
                    std::println("${}: {}", it->first, it->second.totalquantity);
                std::println("{:>9}", "BIDS");
                auto bidStop = std::next(bids.begin(), std::min(depth, bids.size()));
                for (auto it = bids.begin(); it != bidStop; ++it)
                    std::println("${}: {}", it->first, it->second.totalquantity);
            }

            bool validate() const {
                for (auto it = asks.begin(); it != asks.end(); ++it) if (!(it->second.validate())) return false; 
                for (auto it = bids.begin(); it != bids.end(); ++it) if (!(it->second.validate())) return false; 
                return true; 
            }

        private:
            std::vector<Trade> match(Order& order) { 
                Price price = order.price; 
                std::vector<Trade> tradelist; 
                
                if (order.side == Side::BUY) {
                    while (!asks.empty() && (order.type == OrderType::MARKET || price >= asks.begin()->first)) { 
                        PriceLevel& pricelevel = asks.begin()->second; 
                        Quantity decrement = std::min(order.quantity, pricelevel.head->quantity); 
                        order.quantity -= decrement; 
                        pricelevel.head->quantity -= decrement; 
                        pricelevel.totalquantity -= decrement; // decrement totalquantity of pricelevel here
                        
                        tradelist.push_back(Trade(order.id, pricelevel.head->id, pricelevel.head->price, decrement)); 
                        
                        if (pricelevel.head->quantity == 0) {
                            lookup.erase(pricelevel.head->id); 
                            Order* filled = pricelevel.head;
                            pricelevel.remove(filled);
                            pool.deallocate(filled);
                        }
                        if (pricelevel.isEmpty()) asks.erase(asks.begin()); 
                        if (order.quantity == 0) return tradelist; 
                    }
                }
                else {
                while (!bids.empty() && (order.type == OrderType::MARKET || price <= bids.begin()->first)) { // the comparator depends on comp 
                        PriceLevel& pricelevel = bids.begin()->second; // don't use this after if the pricelevel is to be deleted 
                        
                        Quantity decrement = std::min(order.quantity, pricelevel.head->quantity); 
                        order.quantity -= decrement; 
                        pricelevel.head->quantity -= decrement; 
                        pricelevel.totalquantity -= decrement; // decrement totalquantity of pricelevel here

                        tradelist.push_back(Trade(pricelevel.head->id, order.id, pricelevel.head->price, decrement)); 

                        if (pricelevel.head->quantity == 0) {
                            lookup.erase(pricelevel.head->id); 
                            Order* filled = pricelevel.head;
                            pricelevel.remove(filled);
                            pool.deallocate(filled);
                        }
                        if (pricelevel.isEmpty()) bids.erase(bids.begin()); 
                        if (order.quantity == 0) return tradelist; 
                    }
                }
                return tradelist; 
            }
            
            Order* restOrder(Order order) {
                Order* slot = pool.allocate(); 
                if (slot == nullptr) return nullptr; // not enough space

                std::construct_at(slot, order); 
                if (slot->side == Side::BUY) bids[slot->price].append(slot);
                else                         asks[slot->price].append(slot);

                lookup[slot->id] = slot; 
                return slot; 
            }
            MemoryPool<Order, ORDER_CAPACITY> pool; 

            std::map<Price, PriceLevel> asks; 
            std::map<Price, PriceLevel, std::greater<Price>> bids; 
            
            std::unordered_map<OrderId, Order*> lookup; // O(1) lookup
        };
}
