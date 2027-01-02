#pragma once 

#include <array> 
#include <atomic> 
#include <mutex> 
#include <condition_variable>

template <typename T, size_t Capacity = 1024> 
class OptimizedSPSCQueue {
    static_assert(Capacity > 0 && (Capacity & (Capacity - 1)) == 0, "Capacity must be a power of 2"); 

    public: 
        bool try_push(T value) {
            std::size_t t = tail.load(std::memory_order_relaxed); 
            if (t == head.load(std::memory_order_acquire)) 
                return false; 
            
            buffer[t] = value; 
            tail.store((t + 1 ) & (Capacity  - 1), std::memory_order_release); 
    
            return true; 
        }

        bool try_pop(T& value) {
            std::size_t h = head.load(std::memory_order_relaxed); 
            if (h == tail.load(std::memory_order_acquire))
                return false; 
            
            value = buffer[h]; 
            head.store((h + 1) & (Capacity - 1), std::memory_order_release);   

            return true; 
        }

    private: 
        std::array<T, Capacity> buffer; 
        std::atomic<size_t> head{}; 
        std::atomic<size_t> tail{}; 
};

template <typename T, size_t Capacity = 1024> 
class SPSCQueue {
    static_assert(Capacity > 0 && (Capacity & (Capacity - 1)) == 0, "Capacity must be a power of 2"); 

    public: 
        bool try_push(T value) {
            if (count.load(std::memory_order_acquire) == Capacity)
                return false; 
            
            buffer[tail] = value;
            tail.fetch_add(1);  
            tail.fetch_and(Capacity - 1); 

            count.fetch_add(1, std::memory_order_release); 
            
            return true; 
        }

        bool try_pop(T& value) {
            if (count.load(std::memory_order_acquire) == 0)
                return false; 
            
            value = buffer[head];
            head.fetch_add(1); 
            head.fetch_and(Capacity - 1);

            count.fetch_sub(1, std::memory_order_release); 

            return true; 
        }

    private: 
        std::array<T, Capacity> buffer; 
        std::atomic<size_t> head{}; 
        std::atomic<size_t> tail{}; 
        std::atomic<size_t> count{}; 
};

// equivalent queue with synchronization with mutex instead of atomic 
template <typename T, size_t Capacity = 1024> 
class MutexQueue {
    static_assert(Capacity > 0 && (Capacity & (Capacity - 1)) == 0, "Capacity must be a power of 2"); 
    public: 
        bool try_push(T value) {
            std::lock_guard lock(mtx); 
            if (count == Capacity)
                return false; 
            
            buffer[tail++] = value; 
            tail &= (Capacity - 1); 
            count++; 

            return true; 
        }

        bool try_pop(T& value) {
            std::lock_guard lock(mtx); 
            if (count == 0)
                return false; 
            
            value = buffer[head++]; 
            head &= (Capacity - 1); 
            count--; 

            return true; 
        }

    private: 
        std::array<T, Capacity> buffer; 
        size_t head{}; 
        size_t tail{}; 
        size_t count{}; 

        std::mutex mtx; 
};