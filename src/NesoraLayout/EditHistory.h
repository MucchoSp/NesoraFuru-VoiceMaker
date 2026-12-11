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
        future_.clear();
        current_ = state;
        EndGroup();
    }

    bool Record(const State& state, const void* group = nullptr)
    {
        if (state == current_) return false;
        future_.clear();
        if (!group || group != group_) {
            if (previous_.size() == 100) previous_.pop_front();
            previous_.push_back(std::move(current_));
        }
        current_ = state;
        group_ = group;
        return true;
    }

    bool Undo(State& state) { return Step(previous_, future_, state); }
    bool Redo(State& state) { return Step(future_, previous_, state); }
    bool CanRedo() const { return !future_.empty(); }

    void EndGroup() { group_ = nullptr; }

private:
    bool Step(std::deque<State>& from, std::deque<State>& to, State& state)
    {
        EndGroup();
        if (from.empty()) return false;
        to.push_back(std::move(current_));
        current_ = std::move(from.back());
        from.pop_back();
        state = current_;
        return true;
    }

    State current_{};
    std::deque<State> previous_;
    std::deque<State> future_;
    const void* group_ = nullptr;
};
