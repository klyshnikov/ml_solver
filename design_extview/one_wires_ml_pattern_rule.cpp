#include "one_wires_ml_pattern_rule.h"

#include "ml_solver/solver.h"
#include "pattern_topology.h"

namespace patterns {

void OneWiresMlPatternRule::computeCapsBEMOneWire(const::process* processDescr, int matal_layer, const drawn_conductor_piece2d& agressor) const
{
    auto w1 = agressor.width;
    std::ofstream mlSolverLogStream(mlSolverLogFile, std::ios::app);
    mlSolverLogStream << " But BEM output ";

    if(processDescr)
    {
        std::cout << "log2 \n";
        int ln = matal_layer;
        const conductor_layer * cl = processDescr->get_conductor(ln);
        std::cout << "log3 \n";

        ConductorConf2D cc2d;
        // центральный
        drawn_conductor_piece2d central;
        central.metal_num = ln;
        central.width = w1;
        central.pos = 0;
        central.net_number = 1;
        cc2d.add_drawn_conductor_piece(central);

        std::cout << "log4 \n";

        // настройки
        cc2d.set_agressor_net_num(1);
        cc2d.set_horizontal2verticalfactor(1.2);
        cc2d.set_ground_plane_metnum(-1);
        cc2d.set_top_plane_metnum(-1);

        cc2d.sort_conductors();

        real_interfaces_conf* real_conf = new real_interfaces_conf(processDescr, cc2d);

        std::cout << "log5 \n";
        BemFieldSolver2d bem2d;

        if(real_conf)
        {
            try {
                std::cout << "log6 \n";
                bem2d.set_dielectric_split(0.0);
                std::cout << "log7 \n";
                bem2d.set_acc_factor(1.0);
                std::cout << "log8 \n";
                bem2d.ProcessSegments(*real_conf);
                std::cout << "log9 \n";
                bem2d.FindDomains(*real_conf);
                std::cout << "log10 \n";
                bem2d.CreateMesh(*real_conf);
            } catch (std::exception e) {
                std::cout << "log11 \n";
                std::cout << e.what();
            }

            std::cout << "before computing \n";

            if(bem2d.get_num_conductors())
            {
                bem2d.FillMatrix();
                bem2d.ComputeCaps();
                printBemCapString(bem2d, mlSolverLogStream, cc2d.get_agressor_net_num());
                mlSolverLogStream << "\n";
            }
        }

        delete real_conf;
        mlSolverLogStream.close();
    }
    else
    {
        std :: cerr << "Описание процесса не загружено!" << std :: endl;
    }
}

bool OneWiresMlPatternRule::canHandle(const PatternContext& ctx) const
{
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
    //computeCapsBEMOneWire(ctx.prc, aggressor.metal_num, aggressor);

    return answer;
}

void OneWiresMlPatternRule::printBemCapString(const BemFieldSolver2d& bemFieldSolver, std :: ostream& os, int agr_net) const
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

}
