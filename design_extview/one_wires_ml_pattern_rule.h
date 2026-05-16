#pragma once

#include "ipattern_rule.h"
#include "pattern_types.h"

#include "techprocess_reader/ictfile_reader.h"
#include "pattern2d/conductorconf2d.h"
#include "techprocess_description/process_description.h"
#include "fieldsolver2d/fieldsolver2d.h"

namespace patterns {

struct OneWiresMlPatternRule : public IPatternRule {
    std::string_view name() const noexcept override { return "OneWiresMlPattern"; }
    bool canHandle(const PatternContext& ctx) const override;
    bool compute(const PatternContext& ctx, PatternResult& result) const override;
    void computeCapsBEMOneWire(const::process* processDescr, int matal_layer, const drawn_conductor_piece2d& agressor) const;
    void printBemCapString(const BemFieldSolver2d& bemFieldSolver, std :: ostream& os, int agr_net) const;
};

} // namespace patterns
