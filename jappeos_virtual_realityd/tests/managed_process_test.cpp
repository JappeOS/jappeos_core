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
#include <cstdio>
#include <stdexcept>
#include <sys/prctl.h>
#include <sys/wait.h>
#include <thread>
#include <unistd.h>

using namespace std::chrono_literals;
using JappeStudios::JappeOS::VirtualRealityd::Process::ManagedProcess;

namespace
{
    void Check(bool success, const char* message)
    {
        if (!success)
            throw std::runtime_error(message);
    }

    void CheckReaped(pid_t pid)
    {
        Check(waitpid(pid, nullptr, WNOHANG) == -1 && errno == ECHILD, "child was not reaped");
    }

    void TestLifecycle()
    {
        ManagedProcess process;
        process.Stop();
        try
        {
            process.Start("/proc/self/no-such-executable");
            Check(false, "exec failure was hidden");
        }
        catch (const std::system_error& error)
        {
            Check(error.code().value() == ENOENT, "incorrect exec error");
        }
        const pid_t quick = process.Start("/bin/true");
        Check(process.WaitFor(2s), "natural exit missed");
        CheckReaped(quick);

        pid_t pid;
        std::thread caller([&] { pid = process.Start("/bin/sleep", {"30"}); });
        caller.join();
        Check(!process.WaitFor(100ms), "child died with calling thread");
        try
        {
            process.Start("/bin/true");
            Check(false, "duplicate start accepted");
        }
        catch (const std::logic_error&) {}
        process.Stop();
        process.Stop();
        CheckReaped(pid);

        {
            ManagedProcess scoped;
            pid = scoped.Start("/bin/sleep", {"30"});
        }
        CheckReaped(pid);

        // A stopped process cannot handle SIGTERM until resumed.
        pid = process.Start("/bin/sleep", {"30"});
        Check(kill(pid, SIGSTOP) == 0, "SIGSTOP failed");
        int status;
        Check(waitpid(pid, &status, WUNTRACED) == pid && WIFSTOPPED(status), "stop not observed");
        const auto start = std::chrono::steady_clock::now();
        process.Stop(100ms);
        Check(std::chrono::steady_clock::now() - start >= 100ms, "skipped grace period");
        CheckReaped(pid);
    }

    void TestParentDeath()
    {
        // Adopt the orphan so we can inspect its actual termination signal.
        Check(prctl(PR_SET_CHILD_SUBREAPER, 1) == 0, "cannot become subreaper");
        int channel[2];
        Check(pipe(channel) == 0, "pipe failed");
        const pid_t parent = fork();
        Check(parent >= 0, "fork failed");
        if (parent == 0)
        {
            close(channel[0]);
            ManagedProcess process;
            const pid_t child = process.Start("/bin/sleep", {"30"});
            if (write(channel[1], &child, sizeof(child)) != sizeof(child))
                _exit(1);
            for (;;)
                pause();
        }

        close(channel[1]);
        pid_t child;
        Check(read(channel[0], &child, sizeof(child)) == sizeof(child), "child startup failed");
        close(channel[0]);
        Check(kill(parent, SIGKILL) == 0, "parent kill failed");
        int status;
        Check(waitpid(parent, &status, 0) == parent, "parent wait failed");
        for (int i = 0; i < 200; ++i)
        {
            if (waitpid(child, &status, WNOHANG) == child)
            {
                Check(WIFSIGNALED(status) && WTERMSIG(status) == SIGKILL, "wrong exit signal");
                return;
            }
            std::this_thread::sleep_for(10ms);
        }
        kill(child, SIGKILL);
        waitpid(child, nullptr, 0);
        Check(false, "child survived parent death");
    }
}

int main()
{
    try
    {
        TestLifecycle();
        TestParentDeath();
    }
    catch (const std::exception& error)
    {
        std::fprintf(stderr, "%s\n", error.what());
        return 1;
    }
}
