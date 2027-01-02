// WinDirStat - Windows Directory Statistics
// Copyright © WinDirStat Team
//
// SPDX-License-Identifier: GPL-3.0-or-later
// Distributed WITHOUT ANY WARRANTY; see LICENSE.md for details.

#include "pch.h"
#include "HilbertMooreTreeMap.h"

// The partition templates and orientation rules are adapted from the Hilbert
// and Moore Treemap Layouts Prototype by the Visual Analytics Research Group
// at the Hasso Plattner Institute:
// https://github.com/varg-dev/hilbert-moore-treemap-layouts-prototype
//
// MIT License
//
// Copyright (c) 2021 Visual Analytics Research Group at the Chair for Computer
// Graphics Systems at the Hasso Plattner Institute, Potsdam
//
// Permission is hereby granted, free of charge, to any person obtaining a copy
// of this software and associated documentation files (the "Software"), to deal
// in the Software without restriction, including without limitation the rights
// to use, copy, modify, merge, publish, distribute, sublicense, and/or sell
// copies of the Software, and to permit persons to whom the Software is
// furnished to do so, subject to the following conditions:
//
// The above copyright notice and this permission notice shall be included in all
// copies or substantial portions of the Software.
//
// THE SOFTWARE IS PROVIDED "AS IS", WITHOUT WARRANTY OF ANY KIND, EXPRESS OR
// IMPLIED, INCLUDING BUT NOT LIMITED TO THE WARRANTIES OF MERCHANTABILITY,
// FITNESS FOR A PARTICULAR PURPOSE AND NONINFRINGEMENT. IN NO EVENT SHALL THE
// AUTHORS OR COPYRIGHT HOLDERS BE LIABLE FOR ANY CLAIM, DAMAGES OR OTHER
// LIABILITY, WHETHER IN AN ACTION OF CONTRACT, TORT OR OTHERWISE, ARISING FROM,
// OUT OF OR IN CONNECTION WITH THE SOFTWARE OR THE USE OR OTHER DEALINGS IN THE
// SOFTWARE.

namespace
{
    using HilbertMooreTreeMap::Curve;
    using TreeMapLayout::Direction;
    using TreeMapLayout::Rotation;
    using TreeMapLayout::State;

    struct Region
    {
        // Keep shared edges identical through nested splits so both neighbors round to the same pixel.
        double left = 0.0;
        double bottom = 0.0;
        double right = 0.0;
        double top = 0.0;
        State orientation;

        double AspectRatio() const
        {
            const double width = right - left;
            const double height = top - bottom;
            const double shorter = std::min(width, height);
            return shorter > 0.0 ? std::max(width, height) / shorter
                : std::numeric_limits<double>::infinity();
        }

        void Rotate(const Rotation rotation)
        {
            orientation.rotation = static_cast<Rotation>((static_cast<unsigned int>(orientation.rotation)
                + static_cast<unsigned int>(rotation)) % 4);
        }

        void ReverseDirection()
        {
            orientation.direction = orientation.direction == Direction::Clockwise
                ? Direction::Counterclockwise : Direction::Clockwise;
        }

        void SplitHorizontal(Region& first, Region& second, const double fraction) const
        {
            Split(first, second, fraction, orientation.rotation);
        }

        void SplitVertical(Region& first, Region& second, const double fraction) const
        {
            // A vertical split follows the next axis in the rotation.
            const auto axis = static_cast<Rotation>((static_cast<unsigned int>(orientation.rotation) + 1) % 4);
            Split(first, second, fraction, axis);
        }

    private:
        void Split(Region& first, Region& second, const double fraction, const Rotation axis) const
        {
            // Preserve a single shared edge even when the traversal runs in reverse.
            const bool reverse = axis == Rotation::Half || axis == Rotation::Counterclockwise90;
            const double position = std::clamp(reverse ? 1.0 - fraction : fraction, 0.0, 1.0);
            auto& low = reverse ? second : first;
            auto& high = reverse ? first : second;
            low = high = *this;
            if (axis == Rotation::None || axis == Rotation::Half)
                low.right = high.left = position == 1.0 ? right : left + (right - left) * position;
            else
                low.top = high.bottom = position == 1.0 ? top : bottom + (top - bottom) * position;
        }
    };

    enum class Pattern : std::uint8_t
    {
        Identity,
        Hilbert2,
        Moore2,
        Snake3,
        First3,
        Middle3,
        Last3,
        Snake4,
        First4,
        MiddleLeft4,
        MiddleRight4,
        Last4,
        Horizontal4,
        Vertical4,
    };

    double Fraction(const double numerator, const double denominator)
    {
        return denominator > 0.0 ? numerator / denominator : 0.0;
    }

    void Dissect(const Pattern pattern, const std::span<const double> weights,
        const Region& rectangle, const std::span<Region> result)
    {
        switch (pattern) [[msvc::forceinline_calls]]
        {
        case Pattern::Identity:
            result[0] = rectangle;
            break;

        case Pattern::Hilbert2:
            rectangle.SplitHorizontal(result[0], result[1],
                Fraction(weights[0], weights[0] + weights[1]));
            break;

        case Pattern::Moore2:
            rectangle.SplitHorizontal(result[0], result[1],
                Fraction(weights[0], weights[0] + weights[1]));
            result[0].Rotate(Rotation::Clockwise90);
            result[1].Rotate(Rotation::Counterclockwise90);
            break;

        case Pattern::Snake3:
        {
            Region remaining;
            rectangle.SplitHorizontal(result[0], remaining,
                Fraction(weights[0], weights[0] + weights[1] + weights[2]));
            remaining.SplitHorizontal(result[1], result[2],
                Fraction(weights[1], weights[1] + weights[2]));
            break;
        }

        case Pattern::First3:
        {
            Region remaining;
            rectangle.SplitHorizontal(result[0], remaining,
                Fraction(weights[0], weights[0] + weights[1] + weights[2]));
            remaining.SplitVertical(result[2], result[1],
                Fraction(weights[2], weights[1] + weights[2]));
            result[0].Rotate(Rotation::Clockwise90);
            result[1].Rotate(Rotation::Counterclockwise90);
            result[2].Rotate(Rotation::Counterclockwise90);
            break;
        }

        case Pattern::Middle3:
        {
            Region remaining;
            rectangle.SplitVertical(remaining, result[1],
                Fraction(weights[0] + weights[2], weights[0] + weights[1] + weights[2]));
            remaining.SplitHorizontal(result[0], result[2],
                Fraction(weights[0], weights[0] + weights[2]));
            result[0].Rotate(Rotation::Counterclockwise90);
            result[0].ReverseDirection();
            result[2].Rotate(Rotation::Clockwise90);
            result[2].ReverseDirection();
            break;
        }

        case Pattern::Last3:
        {
            Region remaining;
            rectangle.SplitHorizontal(remaining, result[2],
                Fraction(weights[0] + weights[1], weights[0] + weights[1] + weights[2]));
            remaining.SplitVertical(result[0], result[1],
                Fraction(weights[0], weights[0] + weights[1]));
            result[0].Rotate(Rotation::Clockwise90);
            result[1].Rotate(Rotation::Clockwise90);
            result[2].Rotate(Rotation::Counterclockwise90);
            break;
        }

        case Pattern::Snake4:
        {
            Region firstHalf;
            Region secondHalf;
            const double firstWeight = weights[0] + weights[1];
            const double secondWeight = weights[2] + weights[3];
            rectangle.SplitHorizontal(firstHalf, secondHalf,
                Fraction(firstWeight, firstWeight + secondWeight));
            firstHalf.SplitHorizontal(result[0], result[1],
                Fraction(weights[0], firstWeight));
            secondHalf.SplitHorizontal(result[2], result[3],
                Fraction(weights[2], secondWeight));
            break;
        }

        case Pattern::First4:
        {
            Region remaining;
            Region opposite;
            const double total = std::ranges::fold_left(weights, 0.0, std::plus<>{});
            rectangle.SplitHorizontal(result[0], remaining, Fraction(weights[0], total));
            remaining.SplitVertical(opposite, result[1],
                Fraction(weights[2] + weights[3], weights[1] + weights[2] + weights[3]));
            opposite.SplitVertical(result[3], result[2],
                Fraction(weights[3], weights[2] + weights[3]));
            result[0].Rotate(Rotation::Clockwise90);
            result[1].Rotate(Rotation::Counterclockwise90);
            result[2].Rotate(Rotation::Counterclockwise90);
            result[3].Rotate(Rotation::Counterclockwise90);
            break;
        }

        case Pattern::MiddleLeft4:
        {
            Region remaining;
            Region opposite;
            const double total = std::ranges::fold_left(weights, 0.0, std::plus<>{});
            rectangle.SplitVertical(remaining, result[1],
                Fraction(weights[0] + weights[2] + weights[3], total));
            remaining.SplitHorizontal(result[0], opposite,
                Fraction(weights[0], weights[0] + weights[2] + weights[3]));
            opposite.SplitVertical(result[3], result[2],
                Fraction(weights[3], weights[2] + weights[3]));
            result[0].Rotate(Rotation::Counterclockwise90);
            result[0].ReverseDirection();
            result[2].Rotate(Rotation::Clockwise90);
            result[2].ReverseDirection();
            result[3].Rotate(Rotation::Clockwise90);
            result[3].ReverseDirection();
            break;
        }

        case Pattern::MiddleRight4:
        {
            Region remaining;
            Region opposite;
            const double total = std::ranges::fold_left(weights, 0.0, std::plus<>{});
            rectangle.SplitVertical(remaining, result[2],
                Fraction(weights[0] + weights[1] + weights[3], total));
            remaining.SplitHorizontal(opposite, result[3],
                Fraction(weights[0] + weights[1], weights[0] + weights[1] + weights[3]));
            opposite.SplitVertical(result[0], result[1],
                Fraction(weights[0], weights[0] + weights[1]));
            result[0].Rotate(Rotation::Counterclockwise90);
            result[0].ReverseDirection();
            result[1].Rotate(Rotation::Counterclockwise90);
            result[1].ReverseDirection();
            result[3].Rotate(Rotation::Clockwise90);
            result[3].ReverseDirection();
            break;
        }

        case Pattern::Last4:
        {
            Region remaining;
            Region opposite;
            const double total = std::ranges::fold_left(weights, 0.0, std::plus<>{});
            rectangle.SplitHorizontal(remaining, result[3],
                Fraction(weights[0] + weights[1] + weights[2], total));
            remaining.SplitVertical(opposite, result[2],
                Fraction(weights[0] + weights[1], weights[0] + weights[1] + weights[2]));
            opposite.SplitVertical(result[0], result[1],
                Fraction(weights[0], weights[0] + weights[1]));
            result[0].Rotate(Rotation::Clockwise90);
            result[1].Rotate(Rotation::Clockwise90);
            result[2].Rotate(Rotation::Clockwise90);
            result[3].Rotate(Rotation::Counterclockwise90);
            break;
        }

        case Pattern::Horizontal4:
        {
            Region firstHalf;
            Region secondHalf;
            const double middleWeight = weights[1] + weights[2];
            const double outsideWeight = weights[0] + weights[3];
            rectangle.SplitVertical(firstHalf, secondHalf,
                Fraction(outsideWeight, outsideWeight + middleWeight));
            firstHalf.SplitHorizontal(result[0], result[3],
                Fraction(weights[0], outsideWeight));
            secondHalf.SplitHorizontal(result[1], result[2],
                Fraction(weights[1], middleWeight));
            result[0].Rotate(Rotation::Counterclockwise90);
            result[0].ReverseDirection();
            result[3].Rotate(Rotation::Clockwise90);
            result[3].ReverseDirection();
            break;
        }

        case Pattern::Vertical4:
        {
            Region firstHalf;
            Region secondHalf;
            const double firstWeight = weights[0] + weights[1];
            const double secondWeight = weights[2] + weights[3];
            rectangle.SplitHorizontal(firstHalf, secondHalf,
                Fraction(firstWeight, firstWeight + secondWeight));
            firstHalf.SplitVertical(result[0], result[1],
                Fraction(weights[0], firstWeight));
            secondHalf.SplitVertical(result[3], result[2],
                Fraction(weights[3], secondWeight));
            result[0].Rotate(Rotation::Clockwise90);
            result[1].Rotate(Rotation::Clockwise90);
            result[2].Rotate(Rotation::Counterclockwise90);
            result[3].Rotate(Rotation::Counterclockwise90);
            break;
        }
        }
    }

    [[msvc::forceinline]] double AverageAspectRatio(const std::span<const Region> regions)
    {
        [[msvc::flatten]] return std::ranges::fold_left(regions, 0.0,
            [](const double sum, const Region& region) { return sum + region.AspectRatio(); })
            / regions.size();
    }

    void SelectLayout(const std::span<const double> weights, const Region& rectangle,
        const Curve curve, const std::span<Region> best)
    {
        static constexpr std::array identity{ Pattern::Identity };
        static constexpr std::array hilbert2{ Pattern::Hilbert2 };
        static constexpr std::array moore2{ Pattern::Moore2 };
        static constexpr std::array hilbert3{ Pattern::Snake3, Pattern::Middle3 };
        static constexpr std::array moore3{ Pattern::First3, Pattern::Last3 };
        static constexpr std::array hilbert4{
            Pattern::Snake4, Pattern::MiddleLeft4, Pattern::MiddleRight4, Pattern::Horizontal4
        };
        static constexpr std::array moore4{ Pattern::First4, Pattern::Last4, Pattern::Vertical4 };

        std::span<const Pattern> patterns;
        switch (weights.size())
        {
        case 1: patterns = identity; break;
        case 2:
            patterns = curve == Curve::Hilbert
                ? std::span<const Pattern>(hilbert2) : std::span<const Pattern>(moore2);
            break;
        case 3:
            patterns = curve == Curve::Hilbert
                ? std::span<const Pattern>(hilbert3) : std::span<const Pattern>(moore3);
            break;
        case 4:
            patterns = curve == Curve::Hilbert
                ? std::span<const Pattern>(hilbert4) : std::span<const Pattern>(moore4);
            break;
        default:
            std::unreachable();
        }

        // Compare alternatives in a single scratch buffer, retaining the first layout on ties.
        Dissect(patterns.front(), weights, rectangle, best);
        if (patterns.size() == 1) return;
        double bestDifference = std::abs(AverageAspectRatio(best) - 1.0);
        std::array<Region, 4> scratch;
        const auto candidate = std::span(scratch).first(weights.size());
        for (const Pattern pattern : patterns.subspan(1))
        {
            Dissect(pattern, weights, rectangle, candidate);
            const double difference = std::abs(AverageAspectRatio(candidate) - 1.0);
            if (difference < bestDifference)
            {
                std::ranges::copy(candidate, best.begin());
                bestDifference = difference;
            }
        }
    }

    struct Range
    {
        std::size_t begin = 0;
        std::size_t end = 0;
    };

    double RangeWeight(const std::span<const double> prefix, const Range range)
    {
        return prefix[range.end] - prefix[range.begin];
    }

    std::array<Range, 4> PartitionByVariance(const Range range,
        const std::span<const double> prefix)
    {
        const double mean = RangeWeight(prefix, range) / 4.0;
        const auto imbalance = [prefix](const std::size_t begin, const std::size_t middle,
            const std::size_t end)
        {
            return std::abs(prefix[middle] - (prefix[end] + prefix[begin]) / 2.0);
        };

        std::size_t left = range.begin + 1;
        std::size_t right = range.begin + 3;
        double bestVariance = std::numeric_limits<double>::infinity();
        std::array<Range, 4> best{};

        for (std::size_t middle = range.begin + 2; middle < range.end - 1; ++middle) [[msvc::flatten]]
        {
            left = std::min(left, middle - 1);
            right = std::max(right, middle + 1);
            while (left + 1 < middle
                && imbalance(range.begin, left + 1, middle) < imbalance(range.begin, left, middle))
            {
                ++left;
            }
            while (right + 1 < range.end
                && imbalance(middle, right + 1, range.end) < imbalance(middle, right, range.end))
            {
                ++right;
            }

            const std::array candidate{
                Range{ range.begin, left }, Range{ left, middle },
                Range{ middle, right }, Range{ right, range.end },
            };
            const double variance = std::ranges::fold_left(candidate, 0.0,
                [prefix, mean](const double sum, const Range part)
                {
                    const double difference = RangeWeight(prefix, part) - mean;
                    return sum + difference * difference;
                });
            if (variance < bestVariance)
            {
                best = candidate;
                bestVariance = variance;
            }
        }
        return best;
    }

    void LayoutRange(const Region& rectangle, const std::span<const double> prefix,
        const Range range, const Curve curve, std::span<Region> output)
    {
        const std::size_t count = range.end - range.begin;
        if (count == 1)
        {
            output[range.begin] = rectangle;
            return;
        }

        std::array<Range, 4> parts{};
        std::size_t partCount = count;
        if (count <= parts.size())
        {
            for (std::size_t i = 0; i < count; ++i) parts[i] = { range.begin + i, range.begin + i + 1 };
        }
        else
        {
            parts = PartitionByVariance(range, prefix);
            partCount = parts.size();
        }

        std::array<double, 4> partWeights{};
        for (std::size_t i = 0; i < partCount; ++i) partWeights[i] = RangeWeight(prefix, parts[i]);
        if (rectangle.orientation.direction == Direction::Counterclockwise)
            std::ranges::reverse(partWeights.begin(), partWeights.begin() + static_cast<std::ptrdiff_t>(partCount));

        // Terminal splits can write directly into the output range.
        std::array<Region, 4> scratch;
        const auto layout = count <= parts.size() ? output.subspan(range.begin, count) : std::span<Region>(scratch);
        SelectLayout(std::span(partWeights).first(partCount), rectangle, curve, layout);
        if (rectangle.orientation.direction == Direction::Counterclockwise) std::ranges::reverse(layout);
        if (count <= parts.size()) return;

        for (std::size_t i = 0; i < partCount; ++i)
            LayoutRange(layout[i], prefix, parts[i], Curve::Hilbert, output);
    }

    CRect ToPixelRectangle(const Region& region, const CRect& parent)
    {
        // Region coordinates are nonnegative offsets within the parent.
        const auto roundCoordinate = [](const double value) { return static_cast<LONG>(value + 0.5); };
        CRect rectangle(
            parent.left + roundCoordinate(region.left),
            parent.bottom - roundCoordinate(region.top),
            parent.left + roundCoordinate(region.right),
            parent.bottom - roundCoordinate(region.bottom));
        rectangle.left = std::clamp(rectangle.left, parent.left, parent.right);
        rectangle.top = std::clamp(rectangle.top, parent.top, parent.bottom);
        rectangle.right = std::clamp(rectangle.right, parent.left, parent.right);
        rectangle.bottom = std::clamp(rectangle.bottom, parent.top, parent.bottom);
        return rectangle;
    }
}

void HilbertMooreTreeMap::ArrangeChildren(const std::span<const ULONGLONG> weights,
    const CRect& rectangle, const State state, const Curve curve,
    const std::span<TreeMapLayout::ChildRegion> regions)
{
    assert(regions.size() == weights.size());
    if (weights.empty() || rectangle.IsEmpty()) return;

    // Accumulate positive weights directly, using equal shares when all children are empty.
    const bool allEmpty = std::ranges::none_of(weights, std::identity{});
    std::vector<double> prefix;
    prefix.reserve(weights.size() + 1);
    prefix.push_back(0.0);
    for (const auto weight : weights)
    {
        if (allEmpty || weight != 0) prefix.push_back(prefix.back() + (allEmpty ? 1.0 : static_cast<double>(weight)));
    }

    std::vector<Region> layout(prefix.size() - 1);
    const Region root{
        0.0, 0.0, static_cast<double>(rectangle.Width()),
        static_cast<double>(rectangle.Height()), state
    };
    LayoutRange(root, prefix, { 0, layout.size() }, curve, layout);

    auto item = layout.begin();
    for (const auto [i, weight] : std::views::enumerate(weights))
    {
        if (!allEmpty && weight == 0) continue;
        regions[i] = { ToPixelRectangle(*item, rectangle), item->orientation };
        ++item;
    }
}
