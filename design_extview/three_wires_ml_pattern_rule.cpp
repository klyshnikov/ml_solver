#include "three_wires_ml_pattern_rule.h"

#include "ml_solver/solver.h"
#include "ml_generator/generator.cpp"
#include "pattern_topology.h"

#include <QStringList>

namespace patterns {

void ThreeWiresMlPatternRule::computeCapsBEMThreeWire(const::process* processDescr, int matal_layer, const drawn_conductor_piece2d& agressor, const drawn_conductor_piece2d& left, const drawn_conductor_piece2d& right) const
{
    std::ofstream mlSolverLogStream(mlSolverLogFile, std::ios::app);
    mlSolverLogStream << " But BEM output ";

    auto wLeft = left.width;
    auto wRight = right.width;
    auto wAgressor = agressor.width;
    auto sLeft = agressor.left() - left.right();
    auto sRight = right.left() - agressor.right();

    mlSolverLogStream << "(input params for getCapsFromValuesThreeWire: " << wAgressor << " " << wLeft << " " << wRight << " " << sLeft << " " << sRight << " " << matal_layer << " " ") ";

    std::map<std::pair<int,int>, double> ntl;

    getCapsFromValuesThreeWire(processDescr, matal_layer, wAgressor, wLeft, wRight, sLeft, sRight, ntl, true);

    mlSolverLogStream << ntl[{1, 2}] + ntl[{1, 3}] - ntl[{0, 1}] << "\t" << ntl[{1, 2}] << "\t" << ntl[{1, 3}] << "\t" << ntl[{0, 1}] << "\t";
    mlSolverLogStream << std :: endl;

    mlSolverLogStream.close();
}

bool ThreeWiresMlPatternRule::canHandle(const PatternContext& ctx) const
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

bool ThreeWiresMlPatternRule::compute(const PatternContext& ctx, PatternResult& result) const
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

    auto answer = ComputeCapsThreeWires(aggressor, leftVictim, rightVictim, result.capacitances);
    //computeCapsBEMThreeWire(ctx.prc, aggressor.metal_num, aggressor, leftVictim, rightVictim);
    //computeCapsTrue(ctx);

    return answer;
}

void ThreeWiresMlPatternRule::printBemCapString(const BemFieldSolver2d& bemFieldSolver, std :: ostream& os, int agr_net) const
{
    std::cout << "printBemCapString \n";
    if(!bemFieldSolver.result_caps.empty())
    {
        size_t NN = bemFieldSolver.net_numbers.size();
        for(size_t q(0); q < NN; q++)
        {
            int net_num_first = bemFieldSolver.net_numbers[q];
            if(agr_net >= 0 && net_num_first != agr_net)
                continue;
            for(size_t l(0); l < NN; l++)
            {
                int net_num_second = bemFieldSolver.net_numbers[l];
                os << bemFieldSolver.result_caps[q * (NN + 1) + l]  << "\t ";
            }

            os << bemFieldSolver.result_caps[q * (NN + 1) + NN];
        }
    }
    return;
}

void ThreeWiresMlPatternRule::computeCapsTrue(const PatternContext& ctx) const
{
    std::ofstream mlSolverLogStream(mlSolverLogFile, std::ios::app);
    mlSolverLogStream << "  Real caps: ";

    BemFieldSolver2d bem;
    std::map<std::pair<int,int>, double> ntl;
    const double tolerance = 0.05;

    //считаем
    if (!bem.BEM2DExtractor(ctx.cc2d, ctx.prc, ctx.cc2d.get_agressor_net_num(), ntl, tolerance)) {
        return;
    }

    for (auto const& [key, value] : ntl) {
        mlSolverLogStream << ntl[key] << "\t";
    }

    //mlSolverLogStream << ntl[{1, 2}] + ntl[{1, 3}] - ntl[{0, 1}] << "\t" << ntl[{1, 2}] << "\t" << ntl[{1, 3}] << "\t" << ntl[{0, 1}] << "\t";
    mlSolverLogStream << std :: endl;

    mlSolverLogStream.close();
}

}
