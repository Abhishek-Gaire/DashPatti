#pragma once
#include <deque>
#include <vector>

#include "event.hpp"

namespace dash {

// Events are delivered once per frame: the transport callback only enqueues.
class EventQueue {
public:
    void push(const Event& ev) { queue_.push_back(ev); }
    void drain(std::vector<Event>& out) {
        out.clear();
        out.insert(out.end(), queue_.begin(), queue_.end());
        queue_.clear();
    }
    bool empty() const { return queue_.empty(); }

private:
    std::deque<Event> queue_;
};

}  // namespace dash
