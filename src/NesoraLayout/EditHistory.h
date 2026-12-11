// SPDX-License-Identifier: MIT
#pragma once

#include <deque>
#include <utility>

template<class State>
class EditHistory {
public:
    void Reset(const State& state)
    {
        previous_.clear();
        current_ = state;
        EndGroup();
    }

    bool Record(const State& state, const void* group = nullptr)
    {
        if (state == current_) return false;
        if (!group || group != group_) {
            if (previous_.size() == 100) previous_.pop_front();
            previous_.push_back(std::move(current_));
        }
        current_ = state;
        group_ = group;
        return true;
    }

    bool Undo(State& state)
    {
        EndGroup();
        if (previous_.empty()) return false;
        current_ = std::move(previous_.back());
        previous_.pop_back();
        state = current_;
        return true;
    }

    void EndGroup() { group_ = nullptr; }

private:
    State current_{};
    std::deque<State> previous_;
    const void* group_ = nullptr;
};
