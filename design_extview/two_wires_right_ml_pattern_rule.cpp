#include "two_wires_right_ml_pattern_rule.h""

#include "ml_solver/solver.h"
#include "pattern_topology.h"

namespace patterns {

bool TwoWiresRightMlPatternRule::canHandle(const PatternContext& ctx) const
{
    if (hasAnyTopOrBottom(ctx.descr) || hasFarLateral(ctx.descr))
        return false;

    if (!hasNearRight(ctx.descr))
        return false;

    int same_layer_count = 0;
    for (size_t k = 0; k < ctx.cc2d.get_conductors_size(); k++) {
        if (ctx.cc2d.get_drawn_conductor_piece(k).metal_num == ctx.aggressorLayer)
            same_layer_count++;
    }

    return same_layer_count == 2;
}

bool TwoWiresRightMlPatternRule::compute(const PatternContext& ctx, PatternResult& result) const
{
    double dbuToMicrons = ctx.dbuToMicrons;
    int aggressorNetNumber = ctx.cc2d.get_agressor_net_num();

    // Aggressor всегда на индексе 0
    auto aggressor = ctx.cc2d.get_drawn_conductor_piece(0);
    double aggressorWidth = aggressor.width * dbuToMicrons;
    double aggressorPosition = aggressor.pos * dbuToMicrons;

    // Найдём left и right victims (canHandle гарантирует что они есть)
    drawn_conductor_piece2d rightVictim;

    for (size_t k = 0; k < ctx.cc2d.get_conductors_size(); k++) {
        auto conductor = ctx.cc2d.get_drawn_conductor_piece(k);
        if (conductor.net_number == aggressorNetNumber) continue;
        if (conductor.metal_num != ctx.aggressorLayer) continue;

        double conductorPosition = conductor.pos * dbuToMicrons;
        if (conductorPosition >= aggressorPosition) {
            rightVictim = conductor;
        }
    }

    auto answer = ComputeCapsTwoWiresRight(aggressor, rightVictim, result.capacitances);

    return answer;
}

}
