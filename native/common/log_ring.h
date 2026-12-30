#pragma once

#include <stdint.h>
#include <deque>
#include <mutex>
#include <string>

namespace wde {

enum LogLevel : uint32_t {
    kLogInfo  = 0,
    kLogWarn  = 1,
    kLogError = 2
};

struct LogEntry {
    uint32_t level = kLogInfo;
    std::string message;
};

class LogRing {
public:
    static constexpr size_t kMaxEntries = 256;

    void push(uint32_t level, std::string msg) {
        std::lock_guard<std::mutex> lock(mu_);
        if (entries_.size() >= kMaxEntries) {
            entries_.pop_front();
        }
        entries_.push_back(LogEntry{ level, std::move(msg) });
    }

    size_t count() const {
        std::lock_guard<std::mutex> lock(mu_);
        return entries_.size();
    }

    bool pop(uint32_t& out_level, std::string& out_msg) {
        std::lock_guard<std::mutex> lock(mu_);
        if (entries_.empty()) return false;
        out_level = entries_.front().level;
        out_msg = std::move(entries_.front().message);
        entries_.pop_front();
        return true;
    }

    void clear() {
        std::lock_guard<std::mutex> lock(mu_);
        entries_.clear();
    }

private:
    mutable std::mutex mu_;
    std::deque<LogEntry> entries_;
};

}  // namespace wde
