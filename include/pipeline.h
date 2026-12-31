#pragma once
#include "types.h"
#include "order_flow.h"
#include "spsc_queue.h"

#include <print>
#include <string_view>
#include <variant>
#include <vector>

using namespace me; 

// used by Orderbook, returns TradeEvent given OrderEvent into a book 
TradeEvent handleOrderEvent(Orderbook& book, OrderEvent& event, std::vector<Trade>& tradeVec) {
    TradeEvent trade_event;
    Order order = event.order; 
    trade_event.action = event.action; 

    if (trade_event.action == Action::ADD) {
        auto trades = book.addOrder(order, tradeVec); 
        if (trades.has_value())
            trade_event.event = tradeVec; 
        else 
            trade_event.event = trades.error(); 
    }
    else if (trade_event.action == Action::CANCEL) {
        trade_event.event = book.cancelOrder(order.id); 
    }
    else if (trade_event.action == Action::MODIFY) {
        auto trades = book.modifyOrder(order.id, order.price, order.quantity, tradeVec); 
        if (trades.has_value())
            trade_event.event = tradeVec; 
        else 
            trade_event.event = trades.error(); 
    }
    else if (trade_event.action == Action::CLEAR) {
        book.clear(); 
    }
    tradeVec.clear(); 
    return trade_event; 
}

std::string_view toString(RejectReason reason) {
    switch (reason) {
        case RejectReason::POOLFULL:             return "pool full";
        case RejectReason::ZEROQUANTITY:         return "zero quantity";
        case RejectReason::DUPLICATEID:          return "duplicate id";
        case RejectReason::NOLIQUIDITY:          return "no liquidity";
        case RejectReason::QUANTITYOVERFLOW:     return "quantity overflow";
        case RejectReason::INVALIDORDER:         return "invalid order";
        case RejectReason::ORDERNOTFOUND:        return "order not found";
        case RejectReason::TRADEBUFFERNOTEMPTY:  return "trade buffer not empty";
        case RejectReason::COUNT:                break;
    }
    return "unknown";
}

void printTrades(const std::vector<Trade>& trades) {
    for (const Trade& trade: trades) {
        std::println("  TRADE buyer={} seller={} price={} quantity={}", 
                     trade.buyerid, trade.sellerid, trade.price, trade.quantity);
    }
}

// ADD and MODIFY both produce either a list of trades or a RejectReason
void printResult(std::string_view action, const TradeEvent& trade_event) {
    if (auto* trades = std::get_if<std::vector<Trade>>(&trade_event.event)) {
        std::println("{} accepted, {} trade(s)", action, trades->size());
        printTrades(*trades);
    }
    else if (auto* reason = std::get_if<RejectReason>(&trade_event.event)) {
        std::println("{} rejected: {}", action, toString(*reason));
    }
}

// used by publish thread to take trade from SPSC queue and print it
void print(const TradeEvent& trade_event) {
    if (trade_event.action == Action::ADD) {
        printResult("ADD", trade_event);
    }
    else if (trade_event.action == Action::CANCEL) {
        auto* cancelled = std::get_if<bool>(&trade_event.event);
        std::println("CANCEL {}", cancelled && *cancelled ? "accepted" : "rejected: order not found");
    }
    else if (trade_event.action == Action::MODIFY) {
        printResult("MODIFY", trade_event);
    }
    else if (trade_event.action == Action::CLEAR) {
        std::println("CLEAR done");
    }
}
