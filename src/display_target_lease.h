#pragma once

#include <cstddef>
#include <memory>
#include <mutex>
#include <thread>

// Serializes native display mutations. One thread may nest mutations; another
// thread's begin_mutation() fails until the owner's last mutation ends.
namespace display_target {
  class registry_t {
    struct barrier_t {
      std::mutex mutex;
      std::size_t mutations {0};
      std::thread::id mutation_owner;
    };
    std::shared_ptr<barrier_t> barrier_ = std::make_shared<barrier_t>();
  public:
    class mutation_t {
      std::shared_ptr<barrier_t> barrier_;
      friend class registry_t;
      explicit mutation_t(std::shared_ptr<barrier_t> barrier): barrier_(std::move(barrier)) {}
    public:
      mutation_t() = default;
      mutation_t(const mutation_t &) = delete;
      mutation_t &operator=(const mutation_t &) = delete;
      mutation_t(mutation_t &&other) noexcept: barrier_(std::move(other.barrier_)) {}
      ~mutation_t() {
        if (!barrier_) return;
        std::lock_guard lock {barrier_->mutex};
        if (barrier_->mutations && --barrier_->mutations == 0) barrier_->mutation_owner = {};
      }
      explicit operator bool() const { return barrier_ != nullptr; }
    };
    mutation_t begin_mutation() {
      std::lock_guard lock {barrier_->mutex};
      const auto caller = std::this_thread::get_id();
      if (barrier_->mutations != 0 && barrier_->mutation_owner != caller) return {};
      if (barrier_->mutations == 0) barrier_->mutation_owner = caller;
      ++barrier_->mutations;
      return mutation_t {barrier_};
    }
  };
  inline registry_t &leases() { static auto *registry = new registry_t; return *registry; }
}
