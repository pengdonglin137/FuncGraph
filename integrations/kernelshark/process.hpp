#pragma once

#include <csignal>
#include <unistd.h>

#include <QProcess>

class ProcessGroup : public QProcess {
public:
    using QProcess::QProcess;

    void stopProcess()
    {
        const auto pid = static_cast<pid_t>(processId());
        if (pid <= 0 || ::kill(-pid, SIGKILL) != 0)
            QProcess::kill();
    }

protected:
    void setupChildProcess() override
    {
        if (::setsid() < 0)
            ::_exit(126);
    }
};
