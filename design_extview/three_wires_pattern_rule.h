#pragma once

#include "ipattern_rule.h"

namespace patterns {

/**
 * ThreeWiresPatternRule - правило для 3-wire lateral паттерна
 */
struct ThreeWiresPatternRule : public IPatternRule {
    std::string_view name() const noexcept override { return "ThreeWiresPattern"; }
    bool canHandle(const PatternContext& ctx) const override;
    bool compute(const PatternContext& ctx, PatternResult& result) const override;
};

} // namespace patterns
