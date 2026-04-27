#include <iostream>
#include <fstream>
#include <string>

#include "techprocess_reader/ictfile_reader.h"

int main(int argc, char *argv[])
{
    if (argc != 3)
    {
        std::cerr << "Error \n" << "Usage: ./ml_preparation <ict path> <result path>" << std::endl;
    }
    else
    {
        std :: string ictFileName(argv[1]);
        std::string resultPath(argv[2]);
        process* processDescr = ictfile_reader(ictFileName).read_file();
        auto conudctorSize = processDescr->get_conductors_size();

        std::ofstream resultFile(resultPath);
        resultFile << std::to_string(conudctorSize);
        resultFile.close();
    }
}
