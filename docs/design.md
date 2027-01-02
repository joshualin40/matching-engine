# Design

The reasoning behind the main design choices. For measurements, see [benchmarks.md](benchmarks.md).

## Contents

- [Data Containers: `std::map` vs `std::pmr::map` vs `std::array`](#data-containers-stdmap-vs-stdpmrmap-vs-stdarray)
- [Lock-free vs Lock-based SPSC Queue](#lock-free-vs-lock-based-spsc-queue)
- [Order Representation: Intrusive Linked List and Memory Pool](#order-representation-intrusive-linked-list-and-memory-pool)

## Data Containers: `std::map` vs `std::pmr::map` vs `std::array`

## Lock-free vs Lock-based SPSC Queue
The choice of a lock-free queue comes from having exactly one producer thread and one consumer thread. Each index has a single writer, so the threads can synchronize with acquire/release semantics instead of a mutex. 

Synchronization without locks allows for notably better performance. In a lock-based queue, the mutex would have constant contention, introducing high overhead. See the [benchmarking](benchmarks.md#lock-based-vs-lock-free-queues) between the various iterations of the queue. 

## Order Representation: Intrusive Linked List and Memory Pool
