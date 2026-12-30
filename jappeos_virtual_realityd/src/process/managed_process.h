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

#pragma once

#include <chrono>
#include <future>
#include <string>
#include <sys/types.h>
#include <vector>

namespace JappeStudios::JappeOS::VirtualRealityd::Process
{
    /**
     * Single-owner Linux foreground child. Serialize calls and leave SIGCHLD
     * and waitpid for this child to the supervisor. No shell or PATH lookup.
     * The executable must preserve PR_SET_PDEATHSIG (no privileged exec).
     */
    class ManagedProcess final
    {
    public:
        ManagedProcess() = default;
        ~ManagedProcess() noexcept;
        ManagedProcess(const ManagedProcess&) = delete;
        ManagedProcess& operator=(const ManagedProcess&) = delete;

        //
        /**
         * Starts an executable. Returns after exec. The PID is for identification, never signalling.
         * @param executable The path to the executable
         * @param args The args to pass to the process
         * @return The process ID
         */
        pid_t Start(const std::string& executable, const std::vector<std::string>& args = {});

        [[nodiscard]] bool IsRunning() const;
        [[nodiscard]] bool WaitFor(std::chrono::milliseconds timeout) const;

        /**
         * Sends SIGTERM, escalating to SIGKILL after the grace period.
         * @param grace The grace period for stopping the process
         */
        void Stop(std::chrono::milliseconds grace = std::chrono::seconds(5));

    private:
        int _pidfd = -1;
        std::future<int> _exit;
    };
}
