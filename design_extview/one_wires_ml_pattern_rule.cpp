#include "one_wires_ml_pattern_rule.h"

#include "ml_solver/solver.h"
#include "pattern_topology.h"

namespace patterns {

bool OneWiresMlPatternRule::canHandle(const PatternContext& ctx) const
{
    // 3-wire lateral паттерн: aggressor по середине между двумя ближайшими
    // соседями на том же слое, без вертикальных и дальних боковых соседей.
    if (hasAnyTopOrBottom(ctx.descr) || hasFarLateral(ctx.descr) || hasNearLeft(ctx.descr) || hasNearRight(ctx.descr))
        return false;

    int same_layer_count = 0;
    for (size_t k = 0; k < ctx.cc2d.get_conductors_size(); k++) {
        if (ctx.cc2d.get_drawn_conductor_piece(k).metal_num == ctx.aggressorLayer)
            same_layer_count++;
    }

    return same_layer_count == 1;
}

bool OneWiresMlPatternRule::compute(const PatternContext& ctx, PatternResult& result) const
{
    double dbuToMicrons = ctx.dbuToMicrons;
    int aggressorNetNumber = ctx.cc2d.get_agressor_net_num();

    // Aggressor всегда на индексе 0
    auto aggressor = ctx.cc2d.get_drawn_conductor_piece(0);

    auto answer = ComputeCapsOneWire(aggressor, result.capacitances);

    return answer;
}

}
