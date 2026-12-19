// SPDX-License-Identifier: MIT
#pragma once

#include <array>
#include <string_view>
#include <vector>

class ControlExpression {
public:
    enum Variable { X, Base, Frequency, Width, Intensity, Time, Index, Y, F0, Q, VariableCount };
    using Values = std::array<double, VariableCount>;

    explicit ControlExpression(std::string_view text);
    double Evaluate(const Values& values) const;

private:
    class Parser;
    enum Op { Constant, ReadVariable, Negate, Add, Subtract, Multiply, Divide,
              Pow, Exp2, Log2, Exp, Abs, Sign, Min, Max, Clamp };
    struct Instruction { Op op; double constant = 0; Variable variable = X; };
    std::vector<Instruction> code_;
};
