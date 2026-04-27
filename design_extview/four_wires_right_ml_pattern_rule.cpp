#include "four_wires_right_ml_pattern_rule.h"

#include "ml_solver/solver.h"
#include "pattern_topology.h"

namespace patterns {

bool FourWiresRightMlPatternRule::canHandle(const PatternContext& ctx) const
{
    // 3-wire lateral паттерн: aggressor по середине между двумя ближайшими
    // соседями на том же слое, без вертикальных и дальних боковых соседей.
    if (hasAnyTopOrBottom(ctx.descr) || hasFarLateral(ctx.descr))
        return false;

    if (!hasNearLeft(ctx.descr) || !hasNearRight(ctx.descr) || !has_feature(ctx.descr, RIGHTRIGHT))
        return false;

    int same_layer_count = 0;
    for (size_t k = 0; k < ctx.cc2d.get_conductors_size(); k++) {
        if (ctx.cc2d.get_drawn_conductor_piece(k).metal_num == ctx.aggressorLayer)
            same_layer_count++;
    }

    return same_layer_count == 4;
}

bool FourWiresRightMlPatternRule::compute(const PatternContext& ctx, PatternResult& result) const
{
    double dbuToMicrons = ctx.dbuToMicrons;
    int aggressorNetNumber = ctx.cc2d.get_agressor_net_num();

    // Aggressor всегда на индексе 0
    auto aggressor = ctx.cc2d.get_drawn_conductor_piece(0);
    double aggressorWidth = aggressor.width * dbuToMicrons;
    double aggressorPosition = aggressor.pos * dbuToMicrons;

    // Найдём left и right victims (canHandle гарантирует что они есть)
    drawn_conductor_piece2d leftVictim, rightVictim, mostRightVictim;
    std::vector<drawn_conductor_piece2d> rightConductors = {};

    for (size_t k = 0; k < ctx.cc2d.get_conductors_size(); k++) {
        auto conductor = ctx.cc2d.get_drawn_conductor_piece(k);
        if (conductor.net_number == aggressorNetNumber) continue;
        if (conductor.metal_num != ctx.aggressorLayer) continue;

        double conductorPosition = conductor.pos * dbuToMicrons;
        if (conductorPosition < aggressorPosition) {
            leftVictim = conductor;
        } else {
            rightConductors.push_back(conductor);
        }
    }

    if (rightConductors[0].pos * dbuToMicrons < rightConductors[1].pos * dbuToMicrons)
    {
        mostRightVictim = rightConductors[1];
        rightVictim = rightConductors[0];
    }
    else
    {
        mostRightVictim = rightConductors[0];
        rightVictim = rightConductors[1];
    }

    auto answer = ComputeCapsFourWiresRight(aggressor, leftVictim, rightVictim, mostRightVictim, result.capacitances);

    return answer;
}

}
