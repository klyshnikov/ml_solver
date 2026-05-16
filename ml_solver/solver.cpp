#include <torch/torch.h>
#include <torch/script.h>

#include "log/log.h"
#include "solver.h"

#include "techprocess_reader/ictfile_reader.h"
#include "pattern2d/conductorconf2d.h"
#include "techprocess_description/process_description.h"
#include "fieldsolver2d/fieldsolver2d.h"

std::optional<torch::jit::script::Module> getTorchSerializedModel(const std::string& pathToModel)
{
    static std::map<std::string, torch::jit::script::Module> modelByPath;

    if (modelByPath.count(pathToModel) == 0)
    {
        try
        {
            modelByPath[pathToModel] = torch::jit::load(pathToModel);
            modelByPath[pathToModel].eval();
            return modelByPath[pathToModel];
        }
        catch (const std::exception& error)
        {
            LOG_ERROR(error.what());
            return std::nullopt;
        }
    }

    return modelByPath[pathToModel];
}

std::optional<std::vector<double>> predictFromModel(
    torch::jit::script::Module& model,
    const std::vector<double>& inputParams)
{
    try
    {
        torch::NoGradGuard noGrad;

        auto inputTensor = torch::from_blob(
                               const_cast<double*>(inputParams.data()),
                               {1, static_cast<long>(inputParams.size())},
                               torch::TensorOptions().dtype(torch::kFloat64)
                               ).clone();

        inputTensor = inputTensor.to(torch::kFloat32);

        at::Tensor output = model.forward({inputTensor}).toTensor();

        output = output.to(torch::kCPU).flatten();

        std::vector<double> outputVector;
        outputVector.reserve(output.numel());

        for (int64_t i = 0; i < output.numel(); ++i)
        {
            outputVector.push_back(output[i].item<double>());
        }

        return outputVector;
    }
    catch (const std::exception& error)
    {
        LOG_INFO("ERROR");
        LOG_ERROR(error.what());
        return std::nullopt;
    }
}

bool ComputeCapsThreeWires(const drawn_conductor_piece2d& agressor,
                           const drawn_conductor_piece2d& left,
                           const drawn_conductor_piece2d& right,
                           std::map<std::pair<int,int>, double>& capacitances)
{
    std::ofstream mlSolverLogFileStream(mlSolverLogFile, std::ios::app);

    auto wLeft = left.width;
    auto wRight = right.width;
    auto wAgressor = agressor.width;

    auto sLeft = agressor.left() - left.right();
    auto sRight = right.left() - agressor.right();

    std::vector<double> features = {wAgressor, wLeft, wRight, sLeft, sRight};

    const std::string modelPath = modelFolder + "3wire/" "metal_" + std::to_string(agressor.metal_num) + "_" + "3wire" + ".pt";

    LOG_INFO("***************** Use ml for computing caps for pattern 3 wire ******************");

    auto model = getTorchSerializedModel(modelPath);

    if (!model)
        return false;

    auto result = predictFromModel(model.value(), features);

    if (!result)
        return false;

    mlSolverLogFileStream << "3wire features " << wAgressor << " " << wLeft << " " << wRight << " " << sLeft << " " << sRight << " output ";
    for (auto& res : result.value())
    {
        mlSolverLogFileStream << res << " ";
    }

    mlSolverLogFileStream << "path " << modelPath;
    mlSolverLogFileStream << "\n";

    capacitances[{std::min(agressor.net_number, left.net_number),
                  std::max(agressor.net_number, left.net_number)}] = result.value()[1];
    capacitances[{std::min(agressor.net_number, right.net_number),
                  std::max(agressor.net_number, right.net_number)}] = result.value()[2];
    capacitances[{0, agressor.net_number}] = result.value()[3];

    // Теперь посчитаем бемом тоже самое и проверим.

    return true;
}

bool ComputeCapsOneWire(const drawn_conductor_piece2d& agressor,
                           std::map<std::pair<int,int>, double>& capacitances)
{
    std::ofstream mlSolverLogFileStream(mlSolverLogFile, std::ios::app);

    auto wAgressor = agressor.width;

    std::vector<double> features = {wAgressor};

    const std::string modelPath = modelFolder + "1wire/" "metal_" + std::to_string(agressor.metal_num) + "_" + "1wire" + ".pt";

    LOG_INFO("***************** Use ml for computing caps for pattern 1 wire ******************");

    auto model = getTorchSerializedModel(modelPath);

    if (!model)
        return false;

    auto result = predictFromModel(model.value(), features);

    if (!result)
        return false;

    mlSolverLogFileStream << "1wire features " << wAgressor << " output ";
    for (auto& res : result.value())
    {
        mlSolverLogFileStream << res << " ";
    }

    mlSolverLogFileStream << "path " << modelPath;
    mlSolverLogFileStream << "\n";

    capacitances[{0, agressor.net_number}] = result.value()[1];

    return true;
}

bool ComputeCapsTwoWiresLeft(const drawn_conductor_piece2d& agressor,
                             const drawn_conductor_piece2d& left,
                             std::map<std::pair<int,int>, double>& capacitances)
{
    std::ofstream mlSolverLogFileStream(mlSolverLogFile, std::ios::app);

    auto wLeft = left.width;
    auto wAgressor = agressor.width;

    auto sLeft = agressor.left() - left.right();

    std::vector<double> features = {wAgressor, wLeft, sLeft};

    const std::string modelPath = modelFolder + "2wire_left/" "metal_" + std::to_string(agressor.metal_num) + "_" + "2wire_left" + ".pt";

    LOG_INFO("***************** Use ml for computing caps for pattern 2 wire left ******************");

    auto model = getTorchSerializedModel(modelPath);

    if (!model)
        return false;

    auto result = predictFromModel(model.value(), features);

    if (!result)
        return false;

    mlSolverLogFileStream << "2wire features " << wAgressor << " " << wLeft  << " " << sLeft << " output ";
    for (auto& res : result.value())
    {
        mlSolverLogFileStream << res << " ";
    }

    mlSolverLogFileStream << "path " << modelPath;
    mlSolverLogFileStream << "\n";

    capacitances[{std::min(agressor.net_number, left.net_number),
                  std::max(agressor.net_number, left.net_number)}] = result.value()[1];
    capacitances[{0, agressor.net_number}] = result.value()[2];

    return true;
}

bool ComputeCapsTwoWiresRight(const drawn_conductor_piece2d& agressor,
                           const drawn_conductor_piece2d& right,
                           std::map<std::pair<int,int>, double> capacitances)
{
    std::ofstream mlSolverLogFileStream(mlSolverLogFile, std::ios::app);

    auto wRight = right.width;
    auto wAgressor = agressor.width;

    auto sRight = right.left() - agressor.right();

    std::vector<double> features = {wAgressor, wRight, sRight};

    const std::string modelPath = modelFolder + "2wire_right/" "metal_" + std::to_string(agressor.metal_num) + "_" + "2wire_right" + ".pt";

    LOG_INFO("***************** Use ml for computing caps for pattern 2 wire right ******************");

    auto model = getTorchSerializedModel(modelPath);

    if (!model)
        return false;

    auto result = predictFromModel(model.value(), features);

    if (!result)
        return false;

    mlSolverLogFileStream << "2wire_right features " << wAgressor << " " << wRight << " " << sRight << " output ";
    for (auto& res : result.value())
    {
        mlSolverLogFileStream << res << " ";
    }

    mlSolverLogFileStream << "path " << modelPath;
    mlSolverLogFileStream << "\n";

    capacitances[{std::min(agressor.net_number, right.net_number),
                  std::max(agressor.net_number, right.net_number)}] = result.value()[1];
    capacitances[{0, agressor.net_number}] = result.value()[2];

    // Теперь посчитаем бемом тоже самое и проверим.

    return true;
}

bool ComputeCapsFourWiresLeft(const drawn_conductor_piece2d& agressor,
                           const drawn_conductor_piece2d& mostLeft,
                           const drawn_conductor_piece2d& left,
                           const drawn_conductor_piece2d& right,
                           std::map<std::pair<int,int>, double>& capacitances)
{
    std::ofstream mlSolverLogFileStream(mlSolverLogFile, std::ios::app);

    auto wMostLeft = mostLeft.width;
    auto wLeft = left.width;
    auto wRight = right.width;
    auto wAgressor = agressor.width;

    auto sMostLeft = left.left() - mostLeft.right();
    auto sLeft = agressor.left() - left.right();
    auto sRight = right.left() - agressor.right();

    std::vector<double> features = {wAgressor, wMostLeft, wLeft, wRight, sMostLeft, sLeft, sRight};

    const std::string modelPath = modelFolder + "4wire_left/" "metal_" + std::to_string(agressor.metal_num) + "_" + "4wire_left" + ".pt";

    LOG_INFO("***************** Use ml for computing caps for pattern 4 wire left ******************");

    auto model = getTorchSerializedModel(modelPath);

    if (!model)
        return false;

    auto result = predictFromModel(model.value(), features);

    if (!result)
        return false;

    mlSolverLogFileStream << "4wire features " << wAgressor << " " << wMostLeft << " " << wLeft << " " << wRight << " " << sMostLeft << " " << sLeft << " " << sRight << " output ";
    for (auto& res : result.value())
    {
        mlSolverLogFileStream << res << " ";
    }

    mlSolverLogFileStream << "path " << modelPath;
    mlSolverLogFileStream << "\n";

    capacitances[{std::min(agressor.net_number, mostLeft.net_number),
                  std::max(agressor.net_number, mostLeft.net_number)}] = result.value()[1];
    capacitances[{std::min(agressor.net_number, left.net_number),
                  std::max(agressor.net_number, left.net_number)}] = result.value()[2];
    capacitances[{std::min(agressor.net_number, right.net_number),
                  std::max(agressor.net_number, right.net_number)}] = result.value()[3];
    capacitances[{0, agressor.net_number}] = result.value()[4];

    // Теперь посчитаем бемом тоже самое и проверим.

    return true;
}

bool ComputeCapsFourWiresRight(const drawn_conductor_piece2d& agressor,
                              const drawn_conductor_piece2d& left,
                              const drawn_conductor_piece2d& right,
                              const drawn_conductor_piece2d& mostRight,
                              std::map<std::pair<int,int>, double>& capacitances)
{
    std::ofstream mlSolverLogFileStream(mlSolverLogFile, std::ios::app);

    auto wLeft = left.width;
    auto wRight = right.width;
    auto wMostRight = mostRight.width;
    auto wAgressor = agressor.width;

    auto sLeft = agressor.left() - left.right();
    auto sRight = right.left() - agressor.right();
    auto sMostRight = mostRight.left() - right.right();

    std::vector<double> features = {wAgressor, wLeft, wRight, wMostRight, sLeft, sRight, sMostRight};

    const std::string modelPath = modelFolder + "4wire_right/" "metal_" + std::to_string(agressor.metal_num) + "_" + "4wire_right" + ".pt";

    LOG_INFO("***************** Use ml for computing caps for pattern 4 wire right ******************");

    auto model = getTorchSerializedModel(modelPath);

    if (!model)
        return false;

    auto result = predictFromModel(model.value(), features);

    if (!result)
        return false;

    mlSolverLogFileStream << "4wire features " << wAgressor << " " << wLeft << " " << wRight << " " << wMostRight << " " << sLeft << " " << sRight << " " << sMostRight <<  " output ";
    for (auto& res : result.value())
    {
        mlSolverLogFileStream << res << " ";
    }

    mlSolverLogFileStream << "path " << modelPath;
    mlSolverLogFileStream << "\n";

    capacitances[{std::min(agressor.net_number, left.net_number),
                  std::max(agressor.net_number, left.net_number)}] = result.value()[1];
    capacitances[{std::min(agressor.net_number, right.net_number),
                  std::max(agressor.net_number, right.net_number)}] = result.value()[2];
    capacitances[{std::min(agressor.net_number, mostRight.net_number),
                  std::max(agressor.net_number, mostRight.net_number)}] = result.value()[3];
    capacitances[{0, agressor.net_number}] = result.value()[4];

    // Теперь посчитаем бемом тоже самое и проверим.

    return true;
}

std::ostream& printBemCapString(const BemFieldSolver2d& bemFieldSolver, std :: ostream& os, int agr_net)
{
    // const double tolerance = 0.05;

    // if (bem.BEM2DExtractor(ctx.cc2d, ctx.prc,
    //                        ctx.cc2d.get_agressor_net_num(),
    //                        ntl, tolerance)) {
    //     result.capacitances = std::move(ntl);
    //     return true;
    // }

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
    return os;
}

void GetCapsFromBEMOneWire(double w1, process* processDescr, int matal_layer, std :: ofstream ofs)
{
    if(processDescr)
    {
        int ln = matal_layer;
        const conductor_layer * cl = processDescr->get_conductor(ln);

        ConductorConf2D cc2d;
        // центральный
        drawn_conductor_piece2d central;
        central.metal_num = ln;
        central.width = w1;
        central.pos = 0;
        central.net_number = 1;
        cc2d.add_drawn_conductor_piece(central);

        // настройки
        cc2d.set_agressor_net_num(1);
        cc2d.set_horizontal2verticalfactor(1.2);
        cc2d.set_ground_plane_metnum(-1);
        cc2d.set_top_plane_metnum(-1);

        cc2d.sort_conductors();

        real_interfaces_conf* real_conf = new real_interfaces_conf(processDescr, cc2d);

        if(real_conf)
        {
            BemFieldSolver2d bem2d;
            bem2d.set_dielectric_split(0.0);
            bem2d.set_acc_factor(1.0);
            bem2d.ProcessSegments(*real_conf);
            bem2d.FindDomains(*real_conf);
            bem2d.CreateMesh(*real_conf);

            if(bem2d.get_num_conductors())
            {
                bem2d.FillMatrix();
                bem2d.ComputeCaps();
                printBemCapString(bem2d, ofs, cc2d.get_agressor_net_num());
            }
        }

        delete real_conf;
        ofs.close();
    }
    else
    {
        std :: cerr << "Описание процесса не загружено!" << std :: endl;
    }
}
