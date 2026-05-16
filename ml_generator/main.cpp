#include "ml_generator/generator.cpp"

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
