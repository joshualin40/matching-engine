#include "order_flow.h"
#include "orderbook.h"
#include "spsc_queue.h"
#include "types.h"
#include "pipeline.h"

#include <thread> 
#include <vector> 
#include <print> 
#include <atomic>

constexpr size_t EVENT_CAPACITY = 1'048'576; 
constexpr size_t TRADE_CAPACITY = 1'048'576; 

std::atomic<bool> gateway_done{false}; 
std::atomic<bool> matching_done{false}; 

int main() {
    static SPSCQueue<OrderEvent, EVENT_CAPACITY> event_queue; 
    static SPSCQueue<TradeEvent, TRADE_CAPACITY> trade_queue; 

    auto gateway = []() {
        std::vector<OrderEvent> orderevents = benchmark::makeOrderFlow(benchmark::kNumEvents, benchmark::kSeed); 
        for (OrderEvent& event: orderevents) {
            while (!event_queue.try_push(event))
                std::this_thread::yield(); 
        }
        gateway_done.store(true, std::memory_order_release); 
    }; 
    auto matching = []() {
        me::Orderbook book;
        std::vector<Trade> tradeVec; 
        OrderEvent order_event;   
        while (true) {
            if (event_queue.try_pop(order_event)) {
                while (!trade_queue.try_push(handleOrderEvent(book, order_event, tradeVec)))
                    std::this_thread::yield();  
            }
            else if (gateway_done.load(std::memory_order_acquire)) {
                while (event_queue.try_pop(order_event))
                    while (!trade_queue.try_push(handleOrderEvent(book, order_event, tradeVec)))
                        std::this_thread::yield(); 
                break; 
            }
            else {
                std::this_thread::yield(); 
            }
        }

        matching_done.store(true, std::memory_order_release); 
    };
    auto publish = []() {
        TradeEvent trade_event; 
        while (true) {
            if (trade_queue.try_pop(trade_event)) {
                print(trade_event);
            }
            else if (matching_done.load(std::memory_order_acquire)) {
                while (trade_queue.try_pop(trade_event))
                    print(trade_event);
                break;
            }
            else {
                std::this_thread::yield(); 
            }
        }
    }; 

    std::thread gateway_thread(gateway); 
    std::thread matching_thread(matching); 
    std::thread publish_thread(publish); 

    gateway_thread.join(); 
    matching_thread.join(); 
    publish_thread.join(); 
}