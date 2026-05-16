#include "three_wires_pattern_rule.h"

#include "pattern_topology.h"
#include "tech_file/tech_caps.h"
#include "tech_file/tech_pattern.h"

namespace patterns {

// ============================================================================
// ПАТТЕРН: Three Wires Pattern (Lateral Coupling Pattern)
// ============================================================================
// Описание:
//   Этот паттерн обрабатывает случай горизонтальной (lateral) паразитной
//   ёмкости между тремя проводниками, расположенными на одном слое
//   металлизации. Aggressor находится в центре, а два victim проводника
//   расположены слева и справа от него.
//
// Топология:
//   - Все 3 проводника на одном слое ln
//   - Aggressor в центре (между left и right victims)
//   - Left victim слева от aggressor
//   - Right victim справа от aggressor
//   - НЕТ вертикальных соседей (TOP, DOWN и их вариации)
//   - НЕТ дальних боковых соседей (LEFTLEFT, RIGHTRIGHT)
//   - Ровно 3 проводника на слое ln
//
// Вид сбоку (поперечное сечение):
//
//   Layer ln:
//   ┌─────┐  spacing  ┌─────┐  spacing  ┌─────┐
//   │LEFT │◄─────────►│AGGR.│◄─────────►│RIGHT│
//   └─────┘           └─────┘           └─────┘
//      │                 │                 │
//      └────────Cg───────┴────────Cg───────┘
//                        ↓
//   ═══════════════════════════════════════════
//   Ground Plane
//
// Расчёт:
//   Используется метод pat3wires() для вычисления:
//   - Cl_cc: паразитная ёмкость связи между aggressor и left victim
//   - Cr_cc: паразитная ёмкость связи между aggressor и right victim
//   - Cg: ёмкость aggressor относительно земли (ground plane)
//
// ============================================================================
bool ThreeWiresPatternRule::canHandle(const PatternContext& ctx) const
{
    // 3-wire lateral паттерн: aggressor по середине между двумя ближайшими
    // соседями на том же слое, без вертикальных и дальних боковых соседей.
    if (hasAnyTopOrBottom(ctx.descr) || hasFarLateral(ctx.descr))
        return false;

    if (!hasNearLeft(ctx.descr) || !hasNearRight(ctx.descr))
        return false;

    int same_layer_count = 0;
    for (size_t k = 0; k < ctx.cc2d.get_conductors_size(); k++) {
        if (ctx.cc2d.get_drawn_conductor_piece(k).metal_num == ctx.aggressorLayer)
            same_layer_count++;
    }

    return same_layer_count == 3;
}

bool ThreeWiresPatternRule::compute(const PatternContext& ctx, PatternResult& result) const
{
    double dbuToMicrons = ctx.dbuToMicrons;
    int aggressorNetNumber = ctx.cc2d.get_agressor_net_num();

    // Aggressor всегда на индексе 0
    auto aggressor = ctx.cc2d.get_drawn_conductor_piece(0);
    double aggressorWidth = aggressor.width * dbuToMicrons;
    double aggressorPosition = aggressor.pos * dbuToMicrons;

    // Найдём left и right victims (canHandle гарантирует что они есть)
    drawn_conductor_piece2d leftVictim, rightVictim;

    for (size_t k = 0; k < ctx.cc2d.get_conductors_size(); k++) {
        auto conductor = ctx.cc2d.get_drawn_conductor_piece(k);
        if (conductor.net_number == aggressorNetNumber) continue;
        if (conductor.metal_num != ctx.aggressorLayer) continue;

        double conductorPosition = conductor.pos * dbuToMicrons;
        if (conductorPosition < aggressorPosition) {
            leftVictim = conductor;
        } else {
            rightVictim = conductor;
        }
    }

    double leftVictimPosition = std::fabs(leftVictim.pos * dbuToMicrons - aggressorPosition);
    double leftVictimWidth = leftVictim.width * dbuToMicrons;
    double leftSpacing = leftVictimPosition - leftVictimWidth/2.0;

    double rightVictimPosition = std::fabs(rightVictim.pos * dbuToMicrons - aggressorPosition);
    double rightVictimWidth = rightVictim.width * dbuToMicrons;
    double rightSpacing = rightVictimPosition - rightVictimWidth/2.0;

    auto & cModels = tech::CapModelsStorage::get();
    std::string patternName = tech::sP2D_3x1_WIRE;
    int belowLayer = ctx.aggressorLayer > 0 ? ctx.aggressorLayer - 1 : -1;
    std::vector<int> layerIds = { ctx.aggressorLayer, belowLayer };

    double leftCouplingCap = 0;
    double rightCouplingCap = 0;
    double groundCap = 0;
    bool any_success = false;

    // 1. Расчет для ЛЕВОГО соседа
    std::vector<double> capsLeft;
    std::vector<double> argsLeft = { aggressorWidth, leftSpacing };
    if (cModels.getCapValues(ctx.prc, tech::CapModel::COUP_CAP_TYPE, patternName, layerIds, argsLeft, capsLeft) && capsLeft.size() >= 2) {
        leftCouplingCap = capsLeft[1]; // Cc
        groundCap += capsLeft[0] / 2.0; // Половина Cg идет от левой геометрии
        any_success = true;
    }

    // 2. Расчет для ПРАВОГО соседа
    std::vector<double> capsRight;
    std::vector<double> argsRight = { aggressorWidth, rightSpacing };
    if (cModels.getCapValues(ctx.prc, tech::CapModel::COUP_CAP_TYPE, patternName, layerIds, argsRight, capsRight) && capsRight.size() >= 2) {
        rightCouplingCap = capsRight[1]; // Cc
        groundCap += capsRight[0] / 2.0; // Половина Cg идет от правой геометрии
        any_success = true;
    }

    if (any_success) {
        int leftNetNumber = leftVictim.net_number;
        int rightNetNumber = rightVictim.net_number;

        // Left coupling capacitance
        if (leftCouplingCap > 0) {
            result.capacitances[{std::min(aggressorNetNumber, leftNetNumber),
                                 std::max(aggressorNetNumber, leftNetNumber)}] = leftCouplingCap;
        }

        // Right coupling capacitance
        if (rightCouplingCap > 0) {
            result.capacitances[{std::min(aggressorNetNumber, rightNetNumber),
                                 std::max(aggressorNetNumber, rightNetNumber)}] = rightCouplingCap;
        }

        // Ground capacitance
        result.capacitances[{0, aggressorNetNumber}] = groundCap;

        return true;
    }

    return false;
}

} // namespace patterns
