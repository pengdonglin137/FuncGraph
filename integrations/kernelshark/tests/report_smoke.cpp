#include <QApplication>
#include <QComboBox>
#include <QDialog>
#include <QDialogButtonBox>
#include <QFile>
#include <QFileInfo>
#include <QProcess>
#include <QPushButton>
#include <QRegularExpression>
#include <QStatusBar>
#include <QTemporaryDir>
#include <QTimer>

#include "KsMainWindow.hpp"

namespace {
void require(bool condition, const char *message)
{
    if (!condition)
        qFatal("%s", message);
}

QString rawInstance(const QString &argument)
{
    return argument == QStringLiteral("-") ? QString() : argument;
}

QString bufferLabel(const QString &instance)
{
    return instance.isEmpty() ? QStringLiteral("Main buffer") : instance;
}
}

int main(int argc, char **argv)
{
    require(argc == 5 || argc == 6,
            "usage: report-smoke PLUGIN FGREPORT TRACE DEFAULT-INSTANCE|- [SELECTED-INSTANCE|-]");
    QTemporaryDir workspace;
    require(workspace.isValid(), "could not create test workspace");
    qputenv("XDG_CACHE_HOME", workspace.path().toLocal8Bit());
    qputenv("XDG_CONFIG_HOME", workspace.path().toLocal8Bit());
    qputenv("TMPDIR", workspace.path().toLocal8Bit());
    qputenv("FUNCGRAPH_FGREPORT", QFileInfo(QFile::decodeName(argv[2])).absoluteFilePath().toLocal8Bit());
    qputenv("BROWSER", "/bin/true");
    QApplication app(argc, argv);
    const QString defaultInstance = rawInstance(QFile::decodeName(argv[4]));
    const QString selectedInstance = argc == 6 ? rawInstance(QFile::decodeName(argv[5])) : defaultInstance;
    const QString trace = QFileInfo(QFile::decodeName(argv[3])).canonicalFilePath();
    require(!trace.isEmpty(), "trace fixture does not exist");
    KsMainWindow window;
    window.registerPlugins(QFile::decodeName(argv[1]));
    window.show();
    QTimer::singleShot(60000, &window, [] { qFatal("timed out waiting for the report"); });
    QTimer::singleShot(0, &window, [&] {
        window.loadDataFile(trace);
        QAction *analyze = nullptr;
        for (auto *candidate : window.findChildren<QAction *>())
            if (candidate->text() == QStringLiteral("Analyze with FuncGraph"))
                analyze = candidate;
        require(analyze, "report menu is missing");
        QTimer::singleShot(0, &window, [&] {
            auto *dialog = qobject_cast<QDialog *>(QApplication::activeModalWidget());
            require(dialog, "report dialog is missing");
            auto *buffer = dialog->findChild<QComboBox *>(QStringLiteral("funcgraph-report-buffer"));
            require(buffer && buffer->currentText() == bufferLabel(defaultInstance), "incorrect default buffer");
            const int index = buffer->findText(bufferLabel(selectedInstance));
            require(index >= 0, "requested buffer not listed");
            if (selectedInstance != defaultInstance)
                require(buffer->isEnabled(), "buffer selector is disabled despite multiple buffers");
            buffer->setCurrentIndex(index);
            auto *buttons = dialog->findChild<QDialogButtonBox *>();
            require(buttons && buttons->button(QDialogButtonBox::Ok), "Generate Report button is missing");
            buttons->button(QDialogButtonBox::Ok)->click();
        });
        analyze->trigger();
        const auto *process = window.findChild<QProcess *>(QStringLiteral("funcgraph-report-job"));
        require(process, "report process did not start");
        const auto arguments = process->arguments();
        const auto instances = arguments.filter(QRegularExpression(QStringLiteral("^--raw-instance(?:=|$)")));
        require(selectedInstance.isEmpty() ? instances.isEmpty() :
                instances == QStringList{QStringLiteral("--raw-instance=") + selectedInstance}, "wrong raw-instance option");
        const int outputFlag = arguments.indexOf(QStringLiteral("-o"));
        require(outputFlag >= 0, "report output option is missing");
        const auto output = arguments.value(outputFlag + 1);
        QObject::connect(window.statusBar(), &QStatusBar::messageChanged, &window, [&, output](const QString &message) {
            if (message != QStringLiteral("FuncGraph report: ") + output)
                return;
            QFile html(output);
            require(html.open(QIODevice::ReadOnly) && html.peek(128).toLower().contains("<!doctype html>"),
                    "report was not rendered as HTML");
            qInfo("PASS report: %s (%s)", qPrintable(trace), qPrintable(bufferLabel(selectedInstance)));
            window.close();
        });
    });
    return app.exec();
}
