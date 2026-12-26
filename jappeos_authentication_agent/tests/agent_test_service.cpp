/*
 * jappeos_authentication_agent, Authentication agent service for JappeOS.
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

#include "authentication_agent_service.h"
#include "polkit_agent_listener.h"

#include <glib-unix.h>

using namespace JappeStudios::JappeOS::AuthenticationAgent;
using namespace JappeStudios::JappeOS::DaemonCore;

namespace
{
    class Conversation final : public AuthenticationConversation
    {
    public:
        bool Start(const std::string&) override
        {
            OnRequest("Password", false);
            return true;
        }

        void Respond(const char* response) override
        {
            const std::string_view answer(response);
            if (answer == "next")
            {
                OnInfo("Second step");
                OnRequest("Code", true);
            }
            else if (answer == "cancel")
                OnCancelled();
            else
            {
                if (answer != "ok") OnError("Rejected");
                OnAttemptCompleted(answer == "ok");
            }
        }

        void Finish(AuthenticationResult) override
        {
            if (_finished) std::abort();
            _finished = true;
        }

    private:
        bool _finished = false;
    };

    class Requests final : public AuthenticationListener
    {
    public:
        void Start(AuthenticationAgent& agent) override
        {
            AuthenticationRequest request;
            request.actionId = "org.example.test";
            request.message = "Test authentication";
            request.iconName = "dialog-password";
            request.details.emplace("test", "value");
            request.identities.emplace_back("unix-user:1", "one");
            for (int i = 1; i <= 5; ++i)
            {
                request.loginSessionId = std::to_string(i);
                if (i == 4) request.identities.emplace_back("unix-user:2", "two");
                agent.AddSession(std::make_shared<AuthenticationSession>(
                    request, std::make_unique<Conversation>(), i == 5 ? 1500 : 120000));
            }
        }
    };

    class TestLogins final : public LoginMonitor
    {
    public:
        TestLogins()
        {
            _source = g_unix_fd_add(STDIN_FILENO, G_IO_IN, [](int fd, GIOCondition, gpointer data) -> gboolean
            {
                auto& self = *static_cast<TestLogins*>(data);
                char command;
                if (read(fd, &command, 1) == 1)
                {
                    if (command == '+') self._logins.emplace("c2");
                    if (command == '-') self._logins.erase("c2");
                    self.OnChanged();
                }
                return G_SOURCE_CONTINUE;
            }, this);
        }

        ~TestLogins() override { g_source_remove(_source); }
        std::set<std::string> GetLogins() const override { return _logins; }

    private:
        std::set<std::string> _logins{"c1"};
        guint _source;
    };
}

int main(int argc, char** argv)
{
    if (argc != 2) return EXIT_FAILURE;
    Daemon daemon({}, [argv]
    {
        if (std::string_view(argv[1]) == "registration")
            return new AuthenticationAgentService(CreatePolkitListener(std::make_unique<TestLogins>()));
        return new AuthenticationAgentService(std::make_unique<Requests>());
    }, DaemonDBusConfig::Session("org.jappeos.Authentication1"));
    daemon.Run();
}
