#pragma once

#include "ipattern_rule.h"
#include "pattern_types.h"

namespace patterns {

struct FourWiresRightMlPatternRule : public IPatternRule {
    std::string_view name() const noexcept override { return "FourWiresRightMlPattern"; }
    bool canHandle(const PatternContext& ctx) const override;
    bool compute(const PatternContext& ctx, PatternResult& result) const override;
};

} // namespace patterns
