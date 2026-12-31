#pragma once

#include <chrono>
#include <condition_variable>
#include <cstddef>
#include <mutex>
#include <utility>
#include <vector>

namespace fonetro {

// Bounded FIFO used between the UI thread and the dedicated core thread.
// When full, producers choose whether to drop the oldest item (frames/audio:
// keep the freshest data) or refuse the push (commands/notifications).
//
// Storage is a preallocated ring buffer so push/try_pop never allocate on the
// per-frame hot path (T4.1). T must be default-constructible; all instantiated
// payload types (VideoFrame, audio buffers, command/notification variants,
// InputEvent, std::string) satisfy this.
template <typename T>
class BoundedQueue {
public:
   explicit BoundedQueue(size_t capacity)
      : capacity_(capacity > 0 ? capacity : 1), storage_(capacity_)
   {
   }

   BoundedQueue(const BoundedQueue &) = delete;
   BoundedQueue &operator=(const BoundedQueue &) = delete;

   bool push(T value, bool drop_oldest = false)
   {
      std::unique_lock<std::mutex> lock(mutex_);
      if (size_ >= capacity_) {
         if (!drop_oldest) {
            return false;
         }
         head_ = (head_ + 1) % capacity_;
         --size_;
         ++dropped_;
      }
      storage_[(head_ + size_) % capacity_] = std::move(value);
      ++size_;
      lock.unlock();
      not_empty_.notify_one();
      return true;
   }

   bool try_pop(T &out)
   {
      std::lock_guard<std::mutex> lock(mutex_);
      if (size_ == 0) {
         return false;
      }
      out = std::move(storage_[head_]);
      head_ = (head_ + 1) % capacity_;
      --size_;
      return true;
   }

   // Returns false when the queue is closed and drained.
   bool wait_pop(T &out)
   {
      std::unique_lock<std::mutex> lock(mutex_);
      not_empty_.wait(lock, [this]() { return size_ > 0 || closed_; });
      if (size_ == 0) {
         return false;
      }
      out = std::move(storage_[head_]);
      head_ = (head_ + 1) % capacity_;
      --size_;
      return true;
   }

   bool wait_pop(T &out, std::chrono::milliseconds timeout)
   {
      std::unique_lock<std::mutex> lock(mutex_);
      if (!not_empty_.wait_for(lock, timeout, [this]() { return size_ > 0 || closed_; })) {
         return false;
      }
      if (size_ == 0) {
         return false;
      }
      out = std::move(storage_[head_]);
      head_ = (head_ + 1) % capacity_;
      --size_;
      return true;
   }

   void close()
   {
      {
         std::lock_guard<std::mutex> lock(mutex_);
         closed_ = true;
      }
      not_empty_.notify_all();
   }

   size_t size() const
   {
      std::lock_guard<std::mutex> lock(mutex_);
      return size_;
   }

   size_t dropped() const
   {
      std::lock_guard<std::mutex> lock(mutex_);
      return dropped_;
   }

private:
   mutable std::mutex mutex_;
   std::condition_variable not_empty_;
   size_t capacity_;
   size_t head_ = 0;
   size_t size_ = 0;
   size_t dropped_ = 0;
   bool closed_ = false;
   std::vector<T> storage_;
};

} // namespace fonetro
