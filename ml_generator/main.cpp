#include <iostream>
#include <fstream>

#include <QCoreApplication>
#include <QCommandLineParser>
#include <QCommandLineOption>
#include <QStringList>
#include <QTextStream>

#include "techprocess_reader/ictfile_reader.h"
#include "pattern2d/conductorconf2d.h"
#include "techprocess_description/process_description.h"
#include "fieldsolver2d/fieldsolver2d.h"

std::ostream& printBemHeader(const BemFieldSolver2d& bemFieldSolver, std :: ostream& os, int agr_net)
{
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
                os << "C" << net_num_first
                   << net_num_second  << "\t";
            }

            os << "C" << agr_net << "gnd" << net_num_first << std :: endl;
        }
    }
    return os;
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

void generateThreeWirePatterns(QString txtPath, QString capsPath, process* processDescr, int matal_layer)
{
    if(processDescr)
    {
        //         | 2  |       | 1  |       | 3  |
        // паттерн |-w2-|--s12--|-w1-|--s13--|-w3-|
        int ln = matal_layer;
        const conductor_layer * cl = processDescr->get_conductor(ln);
        std :: cout << "имя слоя = " << cl->get_name() << std ::endl;
        std :: cout << "min_w = " << cl->get_min_width() << std :: endl;
        std :: cout << "min_s = " << cl->get_min_spacing() << std :: endl;
        double min_w = cl->get_min_width();
        double min_s = cl->get_min_spacing();
        std::ifstream dataFile(txtPath.toStdString());
        double w1Scale, w2Scale, w3Scale, s12Scale, s13Scale;

        // имя отчета
        bool print_header = false;
        std :: ofstream ofs(capsPath.toStdString());
        while (dataFile >> w1Scale >> w2Scale >> w3Scale >> s12Scale >> s13Scale)
        {
            double cs12 = min_s * (9 * s12Scale + 1);
            double cs13 = min_s * (9 * s13Scale + 1);
            double cw1 = min_w * (9 * w1Scale + 1);
            double cw2 = min_w * (9 * w2Scale + 1);
            double cw3 = min_w * (9 * w3Scale + 1);

            // имя паттерна
            std :: stringstream sstr;
            sstr << "pattern_3wire_" << cw1 << "_" << cw2 << "_" << cw3
                 << "_" << cs12 << "_" << cs13;
            std :: string pat_name = sstr.str();
            std :: cout << "Имя шаблона : " << pat_name << std :: endl;

            ConductorConf2D cc2d;
            // центральный
            drawn_conductor_piece2d central;
            central.metal_num = ln;
            central.width = cw1;
            central.pos = 0;
            central.net_number = 1;
            cc2d.add_drawn_conductor_piece(central);

            // левый
            drawn_conductor_piece2d left;
            left.metal_num = ln;
            left.width = cw2;
            left.pos = -cw2 / 2 - cs12 - cw1 / 2;
            left.net_number = 2;
            cc2d.add_drawn_conductor_piece(left);

            // правый
            drawn_conductor_piece2d right;
            right.metal_num = ln;
            right.width = cw3;
            right.pos = cw3 / 2 + cs13 + cw1 / 2;
            right.net_number = 3;
            cc2d.add_drawn_conductor_piece(right);

            // настройки
            cc2d.set_agressor_net_num(1);
            cc2d.set_horizontal2verticalfactor(1.2);
            cc2d.set_ground_plane_metnum(-1);
            cc2d.set_top_plane_metnum(-1);

            // сохраняем конфигурацию в XML
            // QString patfile = path + "/" + QString::fromStdString(pat_name) +
            //                   QString(".xml");
            // cc2d.write_conf_tofile(patfile.toStdString(), prc_descr);
            cc2d.sort_conductors();

            //считаем

            // BemFieldSolver2d * bem2d;
            real_interfaces_conf * real_conf
                = new real_interfaces_conf(processDescr, cc2d);

            if(real_conf)
            {
                BemFieldSolver2d bem2d;
                bem2d.set_dielectric_split(0.0);
                bem2d.set_acc_factor(1.0);
                bem2d.ProcessSegments(*real_conf);
                bem2d.FindDomains(*real_conf);
                bem2d.CreateMesh(*real_conf);

                //std::cerr<<"nc="<<bem2d->get_num_conductors()<<std::endl;
                if(bem2d.get_num_conductors())
                {
                    //bem2d.FillMatrixG();
                    bem2d.FillMatrix();
                    //std :: cerr << "FillMatrix done!" << std :: endl;
                    try {
                        //bem2d.ComputeCapsG();
                        bem2d.ComputeCaps();
                    }
                    catch (...) {
                        return ;
                    }
                    //bem2d->analyze_caps(conf.get_agressor_net_num());

                    if(print_header)
                    {
                        print_header = false;
                        ofs << "pattern_3wire" << std :: endl;
                        ofs << "w1" << "\t" << "w2" << "\t" << "w3" << "\t"
                            << "\t" << "s12" << "\t" << "s13 \t" ;
                        printBemHeader(bem2d, ofs, cc2d.get_agressor_net_num());
                        ofs << std :: endl;
                    }

                    std :: cerr << pat_name << " \t";
                    printBemCapString(bem2d, std :: cerr, cc2d.get_agressor_net_num());
                    std :: cerr << std :: endl;

                    ofs << cw1 << "\t" << cw2 << "\t" << cw3
                        << "\t" << cs12 << "\t" << cs13 << "\t" ;
                    printBemCapString(bem2d, ofs, cc2d.get_agressor_net_num());
                    ofs << std :: endl;
                }
            }

            delete real_conf;
        }
        ofs.close();
    }
    else
    {
        std :: cerr << "Описание процесса не загружено!" << std :: endl;
    }
}

void generateTwoWireRightPatterns(QString txtPath, QString capsPath, process* processDescr, int matal_layer)
{
    if(processDescr)
    {
        //         | 1  |       | 2  |
        // паттерн |-w1-|--s12--|-w2-|
        int ln = matal_layer;
        const conductor_layer * cl = processDescr->get_conductor(ln);
        std :: cout << "имя слоя = " << cl->get_name() << std ::endl;
        std :: cout << "min_w = " << cl->get_min_width() << std :: endl;
        std :: cout << "min_s = " << cl->get_min_spacing() << std :: endl;
        double min_w = cl->get_min_width();
        double min_s = cl->get_min_spacing();
        std::ifstream dataFile(txtPath.toStdString());
        double w1Scale, w2Scale, s12Scale;

        // имя отчета
        bool print_header = false;
        std :: ofstream ofs(capsPath.toStdString());
        while (dataFile >> w1Scale >> w2Scale >> s12Scale)
        {
            double cs12 = min_s * (9 * s12Scale + 1);
            double cw1 = min_w * (9 * w1Scale + 1);
            double cw2 = min_w * (9 * w2Scale + 1);

            // имя паттерна
            std :: stringstream sstr;
            sstr << "pattern_3wire_" << cw1 << "_" << cw2 << "_"
                 << "_" << cs12;
            std :: string pat_name = sstr.str();
            std :: cout << "Имя шаблона : " << pat_name << std :: endl;

            ConductorConf2D cc2d;
            // центральный
            drawn_conductor_piece2d central;
            central.metal_num = ln;
            central.width = cw1;
            central.pos = 0;
            central.net_number = 1;
            cc2d.add_drawn_conductor_piece(central);

            // правый
            drawn_conductor_piece2d right;
            right.metal_num = ln;
            right.width = cw2;
            right.pos = cw2 / 2 + cs12 + cw1 / 2;
            right.net_number = 2;
            cc2d.add_drawn_conductor_piece(right);

            // настройки
            cc2d.set_agressor_net_num(1);
            cc2d.set_horizontal2verticalfactor(1.2);
            cc2d.set_ground_plane_metnum(-1);
            cc2d.set_top_plane_metnum(-1);

            // сохраняем конфигурацию в XML
            // QString patfile = path + "/" + QString::fromStdString(pat_name) +
            //                   QString(".xml");
            // cc2d.write_conf_tofile(patfile.toStdString(), prc_descr);
            cc2d.sort_conductors();

            //считаем

            // BemFieldSolver2d * bem2d;
            real_interfaces_conf * real_conf
                = new real_interfaces_conf(processDescr, cc2d);

            if(real_conf)
            {
                BemFieldSolver2d bem2d;
                bem2d.set_dielectric_split(0.0);
                bem2d.set_acc_factor(1.0);
                bem2d.ProcessSegments(*real_conf);
                bem2d.FindDomains(*real_conf);
                bem2d.CreateMesh(*real_conf);

                //std::cerr<<"nc="<<bem2d->get_num_conductors()<<std::endl;
                if(bem2d.get_num_conductors())
                {
                    //bem2d.FillMatrixG();
                    bem2d.FillMatrix();
                    //std :: cerr << "FillMatrix done!" << std :: endl;
                    try {
                        //bem2d.ComputeCapsG();
                        bem2d.ComputeCaps();
                    }
                    catch (...) {
                        return ;
                    }
                    //bem2d->analyze_caps(conf.get_agressor_net_num());

                    if(print_header)
                    {
                        print_header = false;
                        ofs << "pattern_3wire" << std :: endl;
                        ofs << "w1" << "\t" << "w2" << "\t" << "w3" << "\t"
                            << "\t" << "s12" << "\t" << "s13 \t" ;
                        printBemHeader(bem2d, ofs, cc2d.get_agressor_net_num());
                        ofs << std :: endl;
                    }

                    std :: cerr << pat_name << " \t";
                    printBemCapString(bem2d, std :: cerr, cc2d.get_agressor_net_num());
                    std :: cerr << std :: endl;

                    ofs << cw1 << "\t" << cw2
                        << "\t" << cs12 << "\t" ;
                    printBemCapString(bem2d, ofs, cc2d.get_agressor_net_num());
                    ofs << std :: endl;
                }
            }

            delete real_conf;
        }
        ofs.close();
    }
    else
    {
        std :: cerr << "Описание процесса не загружено!" << std :: endl;
    }
}

void generateTwoWireLeftPatterns(QString txtPath, QString capsPath, process* processDescr, int matal_layer)
{
    if(processDescr)
    {
        //         | 2  |       | 1  |
        // паттерн |-w2-|--s12--|-w1-|
        int ln = matal_layer;
        const conductor_layer * cl = processDescr->get_conductor(ln);
        std :: cout << "имя слоя = " << cl->get_name() << std ::endl;
        std :: cout << "min_w = " << cl->get_min_width() << std :: endl;
        std :: cout << "min_s = " << cl->get_min_spacing() << std :: endl;
        double min_w = cl->get_min_width();
        double min_s = cl->get_min_spacing();
        std::ifstream dataFile(txtPath.toStdString());
        double w1Scale, w2Scale, s12Scale;

        // имя отчета
        bool print_header = false;
        std :: ofstream ofs(capsPath.toStdString());
        while (dataFile >> w1Scale >> w2Scale >> s12Scale)
        {
            double cs12 = min_s * (9 * s12Scale + 1);
            double cw1 = min_w * (9 * w1Scale + 1);
            double cw2 = min_w * (9 * w2Scale + 1);

            // имя паттерна
            std :: stringstream sstr;
            sstr << "pattern_3wire_" << cw1 << "_" << cw2
                 << "_" << cs12;
            std :: string pat_name = sstr.str();
            std :: cout << "Имя шаблона : " << pat_name << std :: endl;

            ConductorConf2D cc2d;

            // центральный
            drawn_conductor_piece2d central;
            central.metal_num = ln;
            central.width = cw1;
            central.pos = 0;
            central.net_number = 1;
            cc2d.add_drawn_conductor_piece(central);

            // левый
            drawn_conductor_piece2d left;
            left.metal_num = ln;
            left.width = cw2;
            left.pos = -cw2 / 2 - cs12 - cw1 / 2;
            left.net_number = 2;
            cc2d.add_drawn_conductor_piece(left);

            // настройки
            cc2d.set_agressor_net_num(1);
            cc2d.set_horizontal2verticalfactor(1.2);
            cc2d.set_ground_plane_metnum(-1);
            cc2d.set_top_plane_metnum(-1);

            // сохраняем конфигурацию в XML
            // QString patfile = path + "/" + QString::fromStdString(pat_name) +
            //                   QString(".xml");
            // cc2d.write_conf_tofile(patfile.toStdString(), prc_descr);
            cc2d.sort_conductors();

            //считаем

            // BemFieldSolver2d * bem2d;
            real_interfaces_conf * real_conf
                = new real_interfaces_conf(processDescr, cc2d);

            if(real_conf)
            {
                BemFieldSolver2d bem2d;
                bem2d.set_dielectric_split(0.0);
                bem2d.set_acc_factor(1.0);
                bem2d.ProcessSegments(*real_conf);
                bem2d.FindDomains(*real_conf);
                bem2d.CreateMesh(*real_conf);

                //std::cerr<<"nc="<<bem2d->get_num_conductors()<<std::endl;
                if(bem2d.get_num_conductors())
                {
                    //bem2d.FillMatrixG();
                    bem2d.FillMatrix();
                    //std :: cerr << "FillMatrix done!" << std :: endl;
                    try {
                        //bem2d.ComputeCapsG();
                        bem2d.ComputeCaps();
                    }
                    catch (...) {
                        return ;
                    }
                    //bem2d->analyze_caps(conf.get_agressor_net_num());

                    if(print_header)
                    {
                        print_header = false;
                        ofs << "pattern_3wire" << std :: endl;
                        ofs << "w1" << "\t" << "w2" << "\t" << "w3" << "\t"
                            << "\t" << "s12" << "\t" << "s13 \t" ;
                        printBemHeader(bem2d, ofs, cc2d.get_agressor_net_num());
                        ofs << std :: endl;
                    }

                    std :: cerr << pat_name << " \t";
                    printBemCapString(bem2d, std :: cerr, cc2d.get_agressor_net_num());
                    std :: cerr << std :: endl;

                    ofs << cw1 << "\t" << cw2
                        << "\t" << cs12 << "\t" ;
                    printBemCapString(bem2d, ofs, cc2d.get_agressor_net_num());
                    ofs << std :: endl;
                }
            }

            delete real_conf;
        }
        ofs.close();
    }
    else
    {
        std :: cerr << "Описание процесса не загружено!" << std :: endl;
    }
}

void generateOneWirePatterns(QString txtPath, QString capsPath, process* processDescr, int matal_layer)
{
    if(processDescr)
    {
        //         | 1  |
        // паттерн |-w1-|
        int ln = matal_layer;
        const conductor_layer * cl = processDescr->get_conductor(ln);
        std :: cout << "имя слоя = " << cl->get_name() << std ::endl;
        std :: cout << "min_w = " << cl->get_min_width() << std :: endl;
        std :: cout << "min_s = " << cl->get_min_spacing() << std :: endl;
        double min_w = cl->get_min_width();
        double min_s = cl->get_min_spacing();
        std::ifstream dataFile(txtPath.toStdString());
        double w1Scale;

        // имя отчета
        bool print_header = false;
        std :: ofstream ofs(capsPath.toStdString());
        while (dataFile >> w1Scale)
        {
            double cw1 = min_w * (9 * w1Scale + 1);

            // имя паттерна
            std :: stringstream sstr;
            sstr << "pattern_3wire_" << cw1;
            std :: string pat_name = sstr.str();
            std :: cout << "Имя шаблона : " << pat_name << std :: endl;

            ConductorConf2D cc2d;
            // центральный
            drawn_conductor_piece2d central;
            central.metal_num = ln;
            central.width = cw1;
            central.pos = 0;
            central.net_number = 1;
            cc2d.add_drawn_conductor_piece(central);

            // настройки
            cc2d.set_agressor_net_num(1);
            cc2d.set_horizontal2verticalfactor(1.2);
            cc2d.set_ground_plane_metnum(-1);
            cc2d.set_top_plane_metnum(-1);

            // сохраняем конфигурацию в XML
            // QString patfile = path + "/" + QString::fromStdString(pat_name) +
            //                   QString(".xml");
            // cc2d.write_conf_tofile(patfile.toStdString(), prc_descr);
            cc2d.sort_conductors();

            //считаем

            // BemFieldSolver2d * bem2d;
            real_interfaces_conf * real_conf
                = new real_interfaces_conf(processDescr, cc2d);

            if(real_conf)
            {
                BemFieldSolver2d bem2d;
                bem2d.set_dielectric_split(0.0);
                bem2d.set_acc_factor(1.0);
                bem2d.ProcessSegments(*real_conf);
                bem2d.FindDomains(*real_conf);
                bem2d.CreateMesh(*real_conf);

                //std::cerr<<"nc="<<bem2d->get_num_conductors()<<std::endl;
                if(bem2d.get_num_conductors())
                {
                    //bem2d.FillMatrixG();
                    bem2d.FillMatrix();
                    //std :: cerr << "FillMatrix done!" << std :: endl;
                    try {
                        //bem2d.ComputeCapsG();
                        bem2d.ComputeCaps();
                    }
                    catch (...) {
                        return ;
                    }
                    //bem2d->analyze_caps(conf.get_agressor_net_num());

                    if(print_header)
                    {
                        print_header = false;
                        ofs << "pattern_3wire" << std :: endl;
                        ofs << "w1" << "\t" << "w2" << "\t" << "w3" << "\t"
                            << "\t" << "s12" << "\t" << "s13 \t" ;
                        printBemHeader(bem2d, ofs, cc2d.get_agressor_net_num());
                        ofs << std :: endl;
                    }

                    std :: cerr << pat_name << " \t";
                    printBemCapString(bem2d, std :: cerr, cc2d.get_agressor_net_num());
                    std :: cerr << std :: endl;

                    ofs << cw1 << "\t";
                    printBemCapString(bem2d, ofs, cc2d.get_agressor_net_num());
                    ofs << std :: endl;
                }
            }

            delete real_conf;
        }
        ofs.close();
    }
    else
    {
        std :: cerr << "Описание процесса не загружено!" << std :: endl;
    }
}

void generateFourWireLeftPatterns(QString txtPath, QString capsPath, process* processDescr, int matal_layer)
{
    if(processDescr)
    {
        //         | 2  |       | 3  |       | 1  |       | 4  |
        // паттерн |-w2-|--s23--|-w3-|--s13--|-w1-|--s14--|-w4-|
        int ln = matal_layer;
        const conductor_layer * cl = processDescr->get_conductor(ln);
        std :: cout << "имя слоя = " << cl->get_name() << std ::endl;
        std :: cout << "min_w = " << cl->get_min_width() << std :: endl;
        std :: cout << "min_s = " << cl->get_min_spacing() << std :: endl;
        double min_w = cl->get_min_width();
        double min_s = cl->get_min_spacing();
        std::ifstream dataFile(txtPath.toStdString());
        double w1Scale, w2Scale, w3Scale, w4Scale, s23Scale, s13Scale, s14Scale;

        std :: ofstream ofs(capsPath.toStdString());
        while (dataFile >> w1Scale >> w2Scale >> w3Scale >> w4Scale >> s23Scale >> s13Scale >> s14Scale)
        {
            double cs23 = min_s * (9 * s23Scale + 1);
            double cs13 = min_s * (9 * s13Scale + 1);
            double cs14 = min_s * (9 * s14Scale + 1);
            double cw1 = min_w * (9 * w1Scale + 1);
            double cw2 = min_w * (9 * w2Scale + 1);
            double cw3 = min_w * (9 * w3Scale + 1);
            double cw4 = min_w * (9 * w4Scale + 1);

            // имя паттерна
            std :: stringstream sstr;
            sstr << "pattern_3wire_" << cw1 << "_" << cw2 << "_" << cw3 << "_" << cw4
                 << "_" << cs23 << "_" << cs13 << "_" << cs14;
            std :: string pat_name = sstr.str();
            std :: cout << "Имя шаблона : " << pat_name << std :: endl;

            ConductorConf2D cc2d;
            // центральный
            drawn_conductor_piece2d central;
            central.metal_num = ln;
            central.width = cw1;
            central.pos = 0;
            central.net_number = 1;
            cc2d.add_drawn_conductor_piece(central);

            // самый левый
            drawn_conductor_piece2d most_left;
            most_left.metal_num = ln;
            most_left.width = cw2;
            most_left.pos = -cw2/2 - cs23 - cw3 - cs13 - cw1/2;
            most_left.net_number = 2;
            cc2d.add_drawn_conductor_piece(most_left);

            // левый
            drawn_conductor_piece2d left;
            left.metal_num = ln;
            left.width = cw3;
            left.pos = -cw3 / 2 - cs13 - cw1 / 2;
            left.net_number = 3;
            cc2d.add_drawn_conductor_piece(left);

            // правый
            drawn_conductor_piece2d right;
            right.metal_num = ln;
            right.width = cw4;
            right.pos = cw1/2 + cs14 + cw4/2;
            right.net_number = 4;
            cc2d.add_drawn_conductor_piece(right);

            // настройки
            cc2d.set_agressor_net_num(1);
            cc2d.set_horizontal2verticalfactor(1.2);
            cc2d.set_ground_plane_metnum(-1);
            cc2d.set_top_plane_metnum(-1);

            // сохраняем конфигурацию в XML
            // QString patfile = path + "/" + QString::fromStdString(pat_name) +
            //                   QString(".xml");
            // cc2d.write_conf_tofile(patfile.toStdString(), prc_descr);
            cc2d.sort_conductors();

            //считаем

            // BemFieldSolver2d * bem2d;
            real_interfaces_conf * real_conf
                = new real_interfaces_conf(processDescr, cc2d);

            if(real_conf)
            {
                BemFieldSolver2d bem2d;
                bem2d.set_dielectric_split(0.0);
                bem2d.set_acc_factor(1.0);
                bem2d.ProcessSegments(*real_conf);
                bem2d.FindDomains(*real_conf);
                bem2d.CreateMesh(*real_conf);

                //std::cerr<<"nc="<<bem2d->get_num_conductors()<<std::endl;
                if(bem2d.get_num_conductors())
                {
                    //bem2d.FillMatrixG();
                    bem2d.FillMatrix();
                    //std :: cerr << "FillMatrix done!" << std :: endl;
                    try {
                        //bem2d.ComputeCapsG();
                        bem2d.ComputeCaps();
                    }
                    catch (...) {
                        return ;
                    }
                    //bem2d->analyze_caps(conf.get_agressor_net_num());

                    std :: cerr << pat_name << " \t";
                    printBemCapString(bem2d, std :: cerr, cc2d.get_agressor_net_num());
                    std :: cerr << std :: endl;

                    ofs << cw1 << "\t" << cw2 << "\t" << cw3 << "\t" << cw4
                        << "\t" << cs23 << "\t" << cs13 << "\t" << cs14 << "\t" ;
                    printBemCapString(bem2d, ofs, cc2d.get_agressor_net_num());
                    ofs << std :: endl;
                }
            }

            delete real_conf;
        }
        ofs.close();
    }
    else
    {
        std :: cerr << "Описание процесса не загружено!" << std :: endl;
    }
}

void generateFourWireRightPatterns(QString txtPath, QString capsPath, process* processDescr, int matal_layer)
{
    if(processDescr)
    {
        //         | 2  |       | 1  |       | 3  |       | 4  |
        // паттерн |-w2-|--s12--|-w1-|--s13--|-w3-|--s34--|-w4-|
        int ln = matal_layer;
        const conductor_layer * cl = processDescr->get_conductor(ln);
        std :: cout << "имя слоя = " << cl->get_name() << std ::endl;
        std :: cout << "min_w = " << cl->get_min_width() << std :: endl;
        std :: cout << "min_s = " << cl->get_min_spacing() << std :: endl;
        double min_w = cl->get_min_width();
        double min_s = cl->get_min_spacing();
        std::ifstream dataFile(txtPath.toStdString());
        double w1Scale, w2Scale, w3Scale, w4Scale, s12Scale, s13Scale, s34Scale;

        // имя отчета
        std :: ofstream ofs(capsPath.toStdString());
        while (dataFile >> w1Scale >> w2Scale >> w3Scale >> w4Scale >> s12Scale >> s13Scale >> s34Scale)
        {
            double cs12 = min_s * (9 * s12Scale + 1);
            double cs13 = min_s * (9 * s13Scale + 1);
            double cs34 = min_s * (9 * s34Scale + 1);
            double cw1 = min_w * (9 * w1Scale + 1);
            double cw2 = min_w * (9 * w2Scale + 1);
            double cw3 = min_w * (9 * w3Scale + 1);
            double cw4 = min_w * (9 * w4Scale + 1);

            // имя паттерна
            std :: stringstream sstr;
            sstr << "pattern_3wire_" << cw1 << "_" << cw2 << "_" << cw3 << "_" << cw4
                 << "_" << cs12 << "_" << cs13 << "_" << cs34;
            std :: string pat_name = sstr.str();
            std :: cout << "Имя шаблона : " << pat_name << std :: endl;

            ConductorConf2D cc2d;
            // центральный
            drawn_conductor_piece2d central;
            central.metal_num = ln;
            central.width = cw1;
            central.pos = 0;
            central.net_number = 1;
            cc2d.add_drawn_conductor_piece(central);

            // левый
            drawn_conductor_piece2d left;
            left.metal_num = ln;
            left.width = cw2;
            left.pos = -cw2 / 2 - cs12 - cw1 / 2;
            left.net_number = 2;
            cc2d.add_drawn_conductor_piece(left);

            // правый
            drawn_conductor_piece2d right;
            right.metal_num = ln;
            right.width = cw3;
            right.pos = cw3 / 2 + cs13 + cw1 / 2;
            right.net_number = 3;
            cc2d.add_drawn_conductor_piece(right);

            // самый правый
            drawn_conductor_piece2d most_right;
            most_right.metal_num = ln;
            most_right.width = cw4;
            most_right.pos = cw1/2 + cs13 + cw3 + cs34 + cw4/2;
            most_right.net_number = 4;
            cc2d.add_drawn_conductor_piece(most_right);

            // настройки
            cc2d.set_agressor_net_num(1);
            cc2d.set_horizontal2verticalfactor(1.2);
            cc2d.set_ground_plane_metnum(-1);
            cc2d.set_top_plane_metnum(-1);

            // сохраняем конфигурацию в XML
            // QString patfile = path + "/" + QString::fromStdString(pat_name) +
            //                   QString(".xml");
            // cc2d.write_conf_tofile(patfile.toStdString(), prc_descr);
            cc2d.sort_conductors();

            //считаем

            // BemFieldSolver2d * bem2d;
            real_interfaces_conf * real_conf
                = new real_interfaces_conf(processDescr, cc2d);

            if(real_conf)
            {
                BemFieldSolver2d bem2d;
                bem2d.set_dielectric_split(0.0);
                bem2d.set_acc_factor(1.0);
                bem2d.ProcessSegments(*real_conf);
                bem2d.FindDomains(*real_conf);
                bem2d.CreateMesh(*real_conf);

                //std::cerr<<"nc="<<bem2d->get_num_conductors()<<std::endl;
                if(bem2d.get_num_conductors())
                {
                    //bem2d.FillMatrixG();
                    bem2d.FillMatrix();
                    //std :: cerr << "FillMatrix done!" << std :: endl;
                    try {
                        //bem2d.ComputeCapsG();
                        bem2d.ComputeCaps();
                    }
                    catch (...) {
                        return ;
                    }
                    //bem2d->analyze_caps(conf.get_agressor_net_num());

                    std :: cerr << pat_name << " \t";
                    printBemCapString(bem2d, std :: cerr, cc2d.get_agressor_net_num());
                    std :: cerr << std :: endl;

                    ofs << cw1 << "\t" << cw2 << "\t" << cw3 << "\t" << cw4
                        << "\t" << cs12 << "\t" << cs13 << "\t" << cs34 << "\t" ;
                    printBemCapString(bem2d, ofs, cc2d.get_agressor_net_num());
                    ofs << std :: endl;
                }
            }

            delete real_conf;
        }
        ofs.close();
    }
    else
    {
        std :: cerr << "Описание процесса не загружено!" << std :: endl;
    }
}

void generateFiveWirePatterns(QString txtPath, QString capsPath, process* processDescr, int matal_layer)
{
    if(processDescr)
    {
        //         | 2  |       | 3  |       | 1  |       | 4  |       | 5  |
        // паттерн |-w2-|--s23--|-w3-|--s13--|-w1-|--s14--|-w4-|--s45--|-w5-|
        int ln = matal_layer;
        const conductor_layer * cl = processDescr->get_conductor(ln);
        std :: cout << "имя слоя = " << cl->get_name() << std ::endl;
        std :: cout << "min_w = " << cl->get_min_width() << std :: endl;
        std :: cout << "min_s = " << cl->get_min_spacing() << std :: endl;
        double min_w = cl->get_min_width();
        double min_s = cl->get_min_spacing();
        std::ifstream dataFile(txtPath.toStdString());
        double w1Scale, w2Scale, w3Scale, w4Scale, w5Scale, s23Scale, s13Scale, s14Scale, s45Scale;

        // имя отчета
        std :: ofstream ofs(capsPath.toStdString());
        while (dataFile >> w1Scale >> w2Scale >> w3Scale >> w4Scale >> w5Scale >> s23Scale >> s13Scale >> s14Scale >> s45Scale)
        {
            double cs23 = min_s * (9 * s23Scale + 1);
            double cs13 = min_s * (9 * s13Scale + 1);
            double cs14 = min_s * (9 * s14Scale + 1);
            double cs45 = min_s * (9 * s45Scale + 1);
            double cw1 = min_w * (9 * w1Scale + 1);
            double cw2 = min_w * (9 * w2Scale + 1);
            double cw3 = min_w * (9 * w3Scale + 1);
            double cw4 = min_w * (9 * w4Scale + 1);
            double cw5 = min_w * (9 * w5Scale + 1);

            // имя паттерна
            std :: stringstream sstr;
            sstr << "pattern_3wire_" << cw1 << "_" << cw2 << "_" << cw3 << "_" << cw4 << "_" << cw5
                 << "_" << cs23 << "_" << cs13 << "_" << cs14 << "_" << cs45;
            std :: string pat_name = sstr.str();
            std :: cout << "Имя шаблона : " << pat_name << std :: endl;

            ConductorConf2D cc2d;

            // центральный
            drawn_conductor_piece2d central;
            central.metal_num = ln;
            central.width = cw1;
            central.pos = 0;
            central.net_number = 1;
            cc2d.add_drawn_conductor_piece(central);

            // самый левый
            drawn_conductor_piece2d most_left;
            most_left.metal_num = ln;
            most_left.width = cw2;
            most_left.pos = -cw2/2 - cs23 - cw3 - cs13 - cw1/2;
            most_left.net_number = 2;
            cc2d.add_drawn_conductor_piece(most_left);

            // левый
            drawn_conductor_piece2d left;
            left.metal_num = ln;
            left.width = cw3;
            left.pos = -cw3 / 2 - cs13 - cw1 / 2;
            left.net_number = 3;
            cc2d.add_drawn_conductor_piece(left);

            // правый
            drawn_conductor_piece2d right;
            right.metal_num = ln;
            right.width = cw4;
            right.pos = cw4 / 2 + cs14 + cw1 / 2;
            right.net_number = 4;
            cc2d.add_drawn_conductor_piece(right);

            // самый правый
            drawn_conductor_piece2d most_right;
            most_right.metal_num = ln;
            most_right.width = cw5;
            most_right.pos = cw5/2 + cs45 + cw4 + cs14 + cw1/2;
            most_right.net_number = 5;
            cc2d.add_drawn_conductor_piece(most_right);

            // настройки
            cc2d.set_agressor_net_num(1);
            cc2d.set_horizontal2verticalfactor(1.2);
            cc2d.set_ground_plane_metnum(-1);
            cc2d.set_top_plane_metnum(-1);

            // сохраняем конфигурацию в XML
            // QString patfile = path + "/" + QString::fromStdString(pat_name) +
            //                   QString(".xml");
            // cc2d.write_conf_tofile(patfile.toStdString(), prc_descr);
            cc2d.sort_conductors();

            //считаем

            // BemFieldSolver2d * bem2d;
            real_interfaces_conf * real_conf
                = new real_interfaces_conf(processDescr, cc2d);

            if(real_conf)
            {
                BemFieldSolver2d bem2d;
                bem2d.set_dielectric_split(0.0);
                bem2d.set_acc_factor(1.0);
                bem2d.ProcessSegments(*real_conf);
                bem2d.FindDomains(*real_conf);
                bem2d.CreateMesh(*real_conf);

                //std::cerr<<"nc="<<bem2d->get_num_conductors()<<std::endl;
                if(bem2d.get_num_conductors())
                {
                    //bem2d.FillMatrixG();
                    bem2d.FillMatrix();
                    //std :: cerr << "FillMatrix done!" << std :: endl;
                    try {
                        //bem2d.ComputeCapsG();
                        bem2d.ComputeCaps();
                    }
                    catch (...) {
                        return ;
                    }
                    //bem2d->analyze_caps(conf.get_agressor_net_num());

                    std :: cerr << pat_name << " \t";
                    printBemCapString(bem2d, std :: cerr, cc2d.get_agressor_net_num());
                    std :: cerr << std :: endl;

                    ofs << cw1 << "\t" << cw2 << "\t" << cw3 << "\t" << cw4 << "\t" << cw5
                        << "\t" << cs23 << "\t" << cs13 << "\t" << cs14 << "\t" << cs45 << "\t" ;
                    printBemCapString(bem2d, ofs, cc2d.get_agressor_net_num());
                    ofs << std :: endl;
                }
            }

            delete real_conf;
        }
        ofs.close();
    }
    else
    {
        std :: cerr << "Описание процесса не загружено!" << std :: endl;
    }
}

void computeCapsAndXmlThreeWire(QString txtPath, QString capsPath, process* processDescr, int matal_layer)
{

}

int main(int argc, char *argv[])
{
    QCoreApplication app(argc, argv);
    QCoreApplication::setApplicationName("ml_generator");
    QCoreApplication::setApplicationVersion("1.0");

    QCommandLineParser parser;
    parser.setApplicationDescription("ML generator");
    parser.addHelpOption();
    parser.addVersionOption();

    // Разрешённые типы паттернов
    const QStringList allowedTypes = {
        "three_wire",
        "two_wire_right",
        "two_wire_left",
        "one_wire",
        "four_wire_left",
        "four_wire_right",
        "five_wire",
        "three_wire_xml"
    };

    QCommandLineOption typeOption(
        QStringList() << "t" << "type",
        "Pattern type. Allowed values: " + allowedTypes.join(", "),
        "type"
        );

    QCommandLineOption fileOption(
        QStringList() << "f" << "file",
        "Input file path.",
        "file"
        );

    QCommandLineOption outputOption(
        QStringList() << "o" << "output",
        "Output file path.",
        "output"
        );

    QCommandLineOption ictOption(
        QStringList() << "i" << "ict",
        "Ict file path",
        "ict"
        );

    QCommandLineOption metalLayerOption(
        QStringList() << "m" << "metal_layer",
        "Metal layer of pattern",
        "metal_layer"
        );

    parser.addOption(typeOption);
    parser.addOption(fileOption);
    parser.addOption(outputOption);
    parser.addOption(ictOption);
    parser.addOption(metalLayerOption);

    parser.process(app);

    QTextStream out(stdout);
    QTextStream err(stderr);

    // Проверка обязательных аргументов
    if (!parser.isSet(typeOption)) {
        err << "Error: option -t/--type is required.\n";
        parser.showHelp(1);
    }

    if (!parser.isSet(fileOption)) {
        err << "Error: option -f/--file is required.\n";
        parser.showHelp(1);
    }

    if (!parser.isSet(outputOption)) {
        err << "Error: option -o/--output is required.\n";
        parser.showHelp(1);
    }

    if (!parser.isSet(ictOption)) {
        err << "Error: option -i/--ict is required.\n";
        parser.showHelp(1);
    }

    if (!parser.isSet(metalLayerOption)) {
        err << "Error: option -m/--metal_layer is required.\n";
        parser.showHelp(1);
    }

    const QString patternType = parser.value(typeOption);
    const QString filePath = parser.value(fileOption);
    const QString outputPath = parser.value(outputOption);
    const QString ictPath = parser.value(ictOption);
    const int metalLayer = parser.value(metalLayerOption).toInt();

    // Проверка типа паттерна
    if (!allowedTypes.contains(patternType)) {
        err << "Error: invalid pattern type: " << patternType << "\n";
        err << "Allowed values: " << allowedTypes.join(", ") << "\n";
        return 1;
    }

    out << "Pattern type: " << patternType << "\n";
    out << "File path: " << filePath << "\n";
    out << "Output file path: " << outputPath << "\n";
    out << "Ict file path: " << ictPath << "\n";
    out << "Metal layer: " << metalLayer << "\n";

    // Тут дальше твоя логика
    // например:
    // runGenerator(patternType, filePath);

    process* processDescr = ictfile_reader(ictPath.toStdString()).read_file();

    if (patternType == "three_wire")
    {
        generateThreeWirePatterns(filePath, outputPath, processDescr, metalLayer);
    }
    else if (patternType == "two_wire_right")
    {
        generateTwoWireRightPatterns(filePath, outputPath, processDescr, metalLayer);
    }
    else if (patternType == "two_wire_left")
    {
        generateTwoWireLeftPatterns(filePath, outputPath, processDescr, metalLayer);
    }
    else if (patternType == "one_wire")
    {
        generateOneWirePatterns(filePath, outputPath, processDescr, metalLayer);
    }
    else if (patternType == "four_wire_left")
    {
        generateFourWireLeftPatterns(filePath, outputPath, processDescr, metalLayer);
    }
    else if (patternType == "four_wire_right")
    {
        generateFourWireRightPatterns(filePath, outputPath, processDescr, metalLayer);
    }
    else if (patternType =="five_wire")
    {
        generateFiveWirePatterns(filePath, outputPath, processDescr, metalLayer);
    }
    else if (patternType == "three_wire_xml")
    {
        computeCapsAndXmlThreeWire(filePath, outputPath, processDescr, metalLayer);
    }
    else
    {
        out << "Pattern is not supported yet" << "\n";
    }

    return 0;
}
