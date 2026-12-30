/*
 * jappeos_virtual_realityd, Virtual reality daemon for JappeOS.
 * Copyright (C) 2026  The JappeOS team.
 *
 * This program is free software: you can redistribute it and/or modify
 * it under the terms of the GNU Affero General Public License as
 * published by the Free Software Foundation, either version 3 of the
 * License, or (at your option) any later version.
 *
 * This program is distributed in the hope that it will be useful,
 * but WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
 * GNU Affero General Public License for more details.
 *
 * You should have received a copy of the GNU Affero General Public License
 * along with this program.  If not, see <https://www.gnu.org/licenses/>.
 */

#include "managed_process.h"

#include <cerrno>
#include <csignal>
#include <fcntl.h>
#include <stdexcept>
#include <system_error>
#include <sys/prctl.h>
#include <sys/syscall.h>
#include <sys/wait.h>
#include <unistd.h>

namespace JappeStudios::JappeOS::VirtualRealityd::Process
{
    namespace
    {
        struct Child
        {
            pid_t pid;
            int fd;
        };

        [[noreturn]] void Fail(const char* operation, const int error = errno)
        {
            throw std::system_error(error, std::generic_category(), operation);
        }

        // Between fork and exec, avoid allocation, locks and C++ cleanup.
        [[noreturn]] void ChildError(const int pipe, const int error)
        {
            while (write(pipe, &error, sizeof(error)) < 0 && errno == EINTR) {}
            _exit(127);
        }

        int Reap(const pid_t pid)
        {
            int status;
            while (waitpid(pid, &status, 0) < 0)
                if (errno != EINTR)
                    return -errno;
            return status;
        }

        Child Launch(char* const* argv)
        {
            struct sigaction action{};
            if (sigaction(SIGCHLD, nullptr, &action) < 0)
                Fail("sigaction");
            if (action.sa_handler == SIG_IGN || (action.sa_flags & SA_NOCLDWAIT))
                throw std::logic_error("ManagedProcess requires waitable children");

            int errors[2];
            if (pipe2(errors, O_CLOEXEC) < 0)
                Fail("pipe2");

            const pid_t parent = getpid();
            const pid_t pid = fork();
            if (pid == 0)
            {
                close(errors[0]);
                if (prctl(PR_SET_PDEATHSIG, SIGKILL, 0L, 0L, 0L) < 0)
                    ChildError(errors[1], errno);

                // The parent could have died before prctl armed the signal.
                if (getppid() != parent)
                    _exit(127);

                if (close_range(3, ~0U, CLOSE_RANGE_CLOEXEC) < 0)
                    ChildError(errors[1], errno);

                sigset_t empty;
                sigemptyset(&empty);
                if (sigprocmask(SIG_SETMASK, &empty, nullptr) < 0)
                    ChildError(errors[1], errno);

                execv(argv[0], argv);
                ChildError(errors[1], errno);
            }

            const int forkError = errno;
            close(errors[1]);
            if (pid < 0)
            {
                close(errors[0]);
                Fail("fork", forkError);
            }

            int error = 0;
            ssize_t bytes;
            do
                bytes = read(errors[0], &error, sizeof(error));
            while (bytes < 0 && errno == EINTR);
            if (bytes < 0)
                error = errno;
            close(errors[0]);

            if (bytes == 0)
            {
                const int fd = static_cast<int>(syscall(SYS_pidfd_open, pid, 0));
                if (fd >= 0)
                    return {pid, fd};
                error = errno;
            }

            // Our unreaped child still reserves this PID.
            kill(pid, SIGKILL);
            Reap(pid);
            Fail(bytes == 0 ? "pidfd_open" : "child setup or exec", error);
        }
    }

    pid_t ManagedProcess::Start(const std::string& executable, const std::vector<std::string>& args)
    {
        if (IsRunning())
            throw std::logic_error("Child already running");
        Stop();
        if (executable.empty() || executable.front() != '/')
            throw std::invalid_argument("Expected absolute executable path");

        std::vector<char*> argv;
        auto append = [&](const std::string& value)
        {
            if (value.find('\0') != std::string::npos)
                throw std::invalid_argument("Embedded NUL in process argument");
            argv.push_back(const_cast<char*>(value.c_str()));
        };

        append(executable);
        for (const auto& arg : args)
            append(arg);
        argv.push_back(nullptr);

        // Linux ties PDEATHSIG to the creating thread. Keep it alive until
        // waitpid completes, even if the caller of Start was short-lived.
        std::promise<Child> started;
        auto result = started.get_future();
        auto worker = std::async(std::launch::async, [args = argv.data(), ready = std::move(started)]() mutable
        {
            try
            {
                const Child child = Launch(args);
                ready.set_value(child);
                return Reap(child.pid);
            }
            catch (...)
            {
                ready.set_exception(std::current_exception());
                return 0;
            }
        });

        const Child child = result.get();
        _pidfd = child.fd;
        _exit = std::move(worker);
        return child.pid;
    }

    bool ManagedProcess::WaitFor(const std::chrono::milliseconds timeout) const
    {
        return !_exit.valid() || _exit.wait_for(timeout) == std::future_status::ready;
    }

    bool ManagedProcess::IsRunning() const
    {
        return !WaitFor(std::chrono::milliseconds::zero());
    }

    void ManagedProcess::Stop(const std::chrono::milliseconds grace)
    {
        if (!_exit.valid())
            return;

        auto send = [this](const int signal)
        {
            if (syscall(SYS_pidfd_send_signal, _pidfd, signal, nullptr, 0) < 0 && errno != ESRCH)
                Fail("pidfd_send_signal");
        };

        if (IsRunning())
        {
            send(SIGTERM);
            if (!WaitFor(grace))
                send(SIGKILL);
        }

        const int status = _exit.get();
        close(_pidfd);
        _pidfd = -1;
        if (status < 0)
            Fail("waitpid", -status);
    }

    ManagedProcess::~ManagedProcess() noexcept
    {
        try
        {
            Stop();
        }
        catch (...)
        {
            if (_pidfd >= 0)
            {
                syscall(SYS_pidfd_send_signal, _pidfd, SIGKILL, nullptr, 0);
                close(_pidfd);
            }
        }
    }
}
