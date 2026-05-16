#ifndef SOLVER_H
#define SOLVER_H

#include "pattern2d/conductorconf2d.h"

static std::string modelFolder = std::string(EXT_BASE_DIR) + "/src/ml_solver/models/";
static std::string mlSolverLogFile = std::string(EXT_BASE_DIR) + "/ml_solver_log.txt";

bool ComputeCapsThreeWires(const drawn_conductor_piece2d& agressor,
                           const drawn_conductor_piece2d& left,
                           const drawn_conductor_piece2d& right,
                           std::map<std::pair<int,int>, double>& capacitances);

bool ComputeCapsOneWire(const drawn_conductor_piece2d& agressor,
                           std::map<std::pair<int,int>, double>& capacitances);

bool ComputeCapsTwoWiresLeft(const drawn_conductor_piece2d& agressor,
                           const drawn_conductor_piece2d& left,
                           std::map<std::pair<int,int>, double>& capacitances);

bool ComputeCapsTwoWiresRight(const drawn_conductor_piece2d& agressor,
                             const drawn_conductor_piece2d& right,
                             std::map<std::pair<int,int>, double> capacitances);

bool ComputeCapsFourWiresLeft(const drawn_conductor_piece2d& agressor,
                           const drawn_conductor_piece2d& mostLeft,
                           const drawn_conductor_piece2d& left,
                           const drawn_conductor_piece2d& right,
                           std::map<std::pair<int,int>, double>& capacitances);

bool ComputeCapsFourWiresRight(const drawn_conductor_piece2d& agressor,
                               const drawn_conductor_piece2d& left,
                               const drawn_conductor_piece2d& right,
                               const drawn_conductor_piece2d& mostRight,
                               std::map<std::pair<int,int>, double>& capacitances);

#endif // SOLVER_H
