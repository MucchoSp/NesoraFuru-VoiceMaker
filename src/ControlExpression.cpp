// SPDX-License-Identifier: MIT
#include "ControlExpression.h"

#include <algorithm>
#include <charconv>
#include <cmath>
#include <stdexcept>
#include <string>

class ControlExpression::Parser {
public:
    Parser(std::string_view text, std::vector<Instruction>& code) : text_(text), code_(code) {}

    void Parse()
    {
        Sum();
        Space();
        if (!text_.empty()) throw std::runtime_error("Unexpected text after expression");
    }

private:
    void Space()
    {
        const auto first = text_.find_first_not_of(" \t\r\n");
        text_.remove_prefix(first == std::string_view::npos ? text_.size() : first);
    }

    bool Take(char token)
    {
        Space();
        if (text_.empty() || text_.front() != token) return false;
        text_.remove_prefix(1);
        return true;
    }

    void Expect(char token)
    {
        if (!Take(token)) throw std::runtime_error(std::string("Expected '") + token + "'");
    }

    void Sum()
    {
        Product();
        for (;;) {
            if (Take('+')) { Product(); code_.push_back({Add}); }
            else if (Take('-')) { Product(); code_.push_back({Subtract}); }
            else return;
        }
    }

    void Product()
    {
        Unary();
        for (;;) {
            if (Take('*')) { Unary(); code_.push_back({Multiply}); }
            else if (Take('/')) { Unary(); code_.push_back({Divide}); }
            else return;
        }
    }

    void Unary()
    {
        if (Take('-')) { Unary(); code_.push_back({Negate}); }
        else if (Take('+')) Unary();
        else Atom();
    }

    void Atom()
    {
        if (Take('(')) {
            Sum();
            Expect(')');
            return;
        }

        if (text_.empty()) throw std::runtime_error("Expected a number, variable or function");
        const auto end = text_.find_first_not_of("abcdefghijklmnopqrstuvwxyzABCDEFGHIJKLMNOPQRSTUVWXYZ_0123456789");
        const char c = text_.front();
        if ((c >= '0' && c <= '9') || c == '.') {
            double value = 0;
            const auto result = std::from_chars(text_.data(), text_.data() + text_.size(), value);
            if (result.ec != std::errc{} || !std::isfinite(value)) throw std::runtime_error("Invalid number");
            text_.remove_prefix(result.ptr - text_.data());
            code_.push_back({Constant, value});
        } else if (end != 0) {
            const auto name = text_.substr(0, end);
            text_.remove_prefix(name.size());
            Named(name);
        } else {
            throw std::runtime_error("Expected a number, variable or function");
        }
    }

    void Named(std::string_view name)
    {
        static constexpr std::string_view names[] = {"x", "base", "frequency", "width", "intensity", "time", "index", "y", "f0", "q"};
        static_assert(std::size(names) == VariableCount);
        static constexpr struct { std::string_view name; Op op; int arity; } functions[] = {
            {"pow", Pow, 2}, {"exp2", Exp2, 1}, {"log2", Log2, 1}, {"exp", Exp, 1}, {"abs", Abs, 1},
            {"sign", Sign, 1}, {"min", Min, 2}, {"max", Max, 2}, {"clamp", Clamp, 3},
        };

        for (int i = 0; i < VariableCount; ++i) {
            if (name != names[i]) continue;
            code_.push_back({ReadVariable, 0, static_cast<Variable>(i)});
            return;
        }
        for (const auto& function : functions) {
            if (name != function.name) continue;
            Expect('(');
            for (int argument = 0; argument < function.arity; ++argument) {
                if (argument) Expect(',');
                Sum();
            }
            Expect(')');
            code_.push_back({function.op});
            return;
        }
        throw std::runtime_error("Unknown name: " + std::string(name));
    }

    std::string_view text_;
    std::vector<Instruction>& code_;
};

ControlExpression::ControlExpression(std::string_view text)
{
    if (text.size() > 512) throw std::runtime_error("Expression is longer than 512 bytes");
    Parser(text, code_).Parse();
}

double ControlExpression::Evaluate(const Values& values) const
{
    std::array<double, 512> stack;
    std::size_t depth = 0;
    auto pop = [&] { return stack[--depth]; };
    for (const auto& instruction : code_) {
        double result = 0;
        if (instruction.op == Constant) result = instruction.constant;
        else if (instruction.op == ReadVariable) result = values[instruction.variable];
        else {
            const double last = pop();
            switch (instruction.op) {
                case Negate: result = -last; break;
                case Exp2: result = std::exp2(last); break;
                case Log2: result = std::log2(last); break;
                case Exp: result = std::exp(last); break;
                case Abs: result = std::abs(last); break;
                case Sign: result = (last > 0) - (last < 0); break;
                case Add: result = pop() + last; break;
                case Subtract: result = pop() - last; break;
                case Multiply: result = pop() * last; break;
                case Divide: result = pop() / last; break;
                case Pow: result = std::pow(pop(), last); break;
                case Min: result = std::min(pop(), last); break;
                case Max: result = std::max(pop(), last); break;
                case Clamp: {
                    const double lower = pop();
                    if (lower > last) throw std::runtime_error("clamp: minimum exceeds maximum");
                    result = std::clamp(pop(), lower, last);
                    break;
                }
                case Constant: case ReadVariable: break;
            }
        }
        if (!std::isfinite(result)) throw std::runtime_error("Expression produced a non-finite value");
        stack[depth++] = result;
    }
    return stack[0];
}
