#include "browser.h"
#include <QApplication>
#include <QCommandLineParser>

int main(int argc, char **argv)
{
    QApplication app(argc, argv);
    QApplication::setApplicationName("Tilefinch Qt");
    QCommandLineParser parser;
    parser.addHelpOption();
    parser.addOption({"fixture", "Open a trusted local HTML file.", "path"});
    parser.addOption({"profile", "Persist site storage for the initial web address only.", "dir"});
    parser.addOption({"downloads", "Allow confirmed HTTPS downloads into a private directory.", "dir"});
    parser.addOption({"memory-mib", "Page budget in MiB (16–512).", "MiB",
                      QString::number(Browser::DefaultMemoryMiB)});
    parser.addPositionalArgument("url", "Initial web address.", "[url]");
    parser.process(app);
    const auto args = parser.positionalArguments();
    const unsigned memoryMiB = parser.value("memory-mib").toUInt();
    if (memoryMiB < TILEFINCH_MIN_MIB || memoryMiB > TILEFINCH_MAX_MIB ||
        args.size() > 1 || (parser.isSet("fixture") && !args.isEmpty()) ||
        (parser.isSet("profile") && (args.isEmpty() || parser.value("profile").isEmpty())) ||
        (parser.isSet("downloads") && parser.value("downloads").isEmpty()))
        parser.showHelp(2);

    Browser browser;
    if (!browser.start(args.value(0), parser.value("fixture"), memoryMiB,
                       parser.value("profile"), parser.value("downloads"))) return 1;
    browser.show();
    return app.exec();
}
