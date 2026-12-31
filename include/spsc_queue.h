#pragma once 

#include <cstddef> 
#include <array> 
#include <atomic> 

template <typename T, size_t Capacity = 1024> 
class SPSCQueue {
    static_assert(Capacity > 0 && (Capacity & (Capacity - 1)) == 0, "Capacity must be a power of 2"); 

    public: 
        bool try_push(T value) {
            if (count.load() == Capacity)
                return false; 
            
            buffer[tail] = value;
            tail.fetch_add(1);  
            tail.fetch_and(Capacity - 1); 

            count.fetch_add(1); 
            
            return true; 
        }

        bool try_pop(T& value) {
            if (count.load() == 0)
                return false; 
            
            value = buffer[head];
            head.fetch_add(1); 
            head.fetch_and(Capacity - 1);

            count.fetch_sub(1); 

            return true; 
        }

    private: 
        std::array<T, Capacity> buffer; 
        std::atomic<size_t> head{}; 
        std::atomic<size_t> tail{}; 
        std::atomic<size_t> count{}; 
};