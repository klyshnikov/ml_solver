#pragma once

#include "ipattern_rule.h"
#include "pattern_types.h"

namespace patterns {

struct FourWiresLeftMlPatternRule : public IPatternRule {
    std::string_view name() const noexcept override { return "FourWiresLeftMlPattern"; }
    bool canHandle(const PatternContext& ctx) const override;
    bool compute(const PatternContext& ctx, PatternResult& result) const override;
};

} // namespace patterns
