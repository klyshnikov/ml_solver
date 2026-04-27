#include "four_wires_left_ml_pattern_rule.h"

#include "ml_solver/solver.h"
#include "pattern_topology.h"

namespace patterns {

bool FourWiresLeftMlPatternRule::canHandle(const PatternContext& ctx) const
{
    // 3-wire lateral паттерн: aggressor по середине между двумя ближайшими
    // соседями на том же слое, без вертикальных и дальних боковых соседей.
    if (hasAnyTopOrBottom(ctx.descr) || hasFarLateral(ctx.descr))
        return false;

    if (!hasNearLeft(ctx.descr) || !hasNearRight(ctx.descr) || !has_feature(ctx.descr, LEFTLEFT))
        return false;

    int same_layer_count = 0;
    for (size_t k = 0; k < ctx.cc2d.get_conductors_size(); k++) {
        if (ctx.cc2d.get_drawn_conductor_piece(k).metal_num == ctx.aggressorLayer)
            same_layer_count++;
    }

    return same_layer_count == 4;
}

bool FourWiresLeftMlPatternRule::compute(const PatternContext& ctx, PatternResult& result) const
{
    double dbuToMicrons = ctx.dbuToMicrons;
    int aggressorNetNumber = ctx.cc2d.get_agressor_net_num();

    // Aggressor всегда на индексе 0
    auto aggressor = ctx.cc2d.get_drawn_conductor_piece(0);
    double aggressorWidth = aggressor.width * dbuToMicrons;
    double aggressorPosition = aggressor.pos * dbuToMicrons;

    // Найдём left и right victims (canHandle гарантирует что они есть)
    drawn_conductor_piece2d mostLeftVictim, leftVictim, rightVictim;
    std::vector<drawn_conductor_piece2d> leftConductors = {};

    for (size_t k = 0; k < ctx.cc2d.get_conductors_size(); k++) {
        auto conductor = ctx.cc2d.get_drawn_conductor_piece(k);
        if (conductor.net_number == aggressorNetNumber) continue;
        if (conductor.metal_num != ctx.aggressorLayer) continue;

        double conductorPosition = conductor.pos * dbuToMicrons;
        if (conductorPosition > aggressorPosition) {
            rightVictim = conductor;
        } else {
            leftConductors.push_back(conductor);
        }
    }

    if (leftConductors[0].pos * dbuToMicrons < leftConductors[1].pos * dbuToMicrons)
    {
        mostLeftVictim = leftConductors[0];
        leftVictim = leftConductors[1];
    }
    else
    {
        mostLeftVictim = leftConductors[1];
        leftVictim = leftConductors[0];
    }

    auto answer = ComputeCapsFourWiresLeft(aggressor, mostLeftVictim, leftVictim, rightVictim, result.capacitances);

    return answer;
}

}
