/*
 * jappeos_core, Core system management daemon for JappeOS.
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

#include "dbus_wrapper.h"

#include <format>
#include <chrono>
#include <unistd.h>
#include <cerrno>
#include <fcntl.h>
#include <system_error>

namespace JappeStudios::JappeOS::JappeOSCore
{
    namespace
    {
        bool IsAsciiAlpha(const char c) noexcept
        {
            return (c >= 'A' && c <= 'Z') || (c >= 'a' && c <= 'z');
        }

        bool IsAsciiDigit(const char c) noexcept
        {
            return c >= '0' && c <= '9';
        }

        bool IsAsciiAlnum(const char c) noexcept
        {
            return IsAsciiAlpha(c) || IsAsciiDigit(c);
        }

        std::string EscapeForLog(const std::string_view value)
        {
            constexpr char hex[] = "0123456789ABCDEF";

            std::string out;
            out.reserve(value.size());
            for (const unsigned char c : value)
            {
                if (c >= 0x20 && c <= 0x7E && c != '\\')
                {
                    out.push_back(static_cast<char>(c));
                    continue;
                }

                out += "\\x";
                out.push_back(hex[c >> 4]);
                out.push_back(hex[c & 0x0F]);
            }
            return out;
        }

        std::string CurrentSignature(DBusMessageIter& it)
        {
            std::unique_ptr<char, decltype(&dbus_free)> sig(dbus_message_iter_get_signature(&it), dbus_free);
            if (!sig)
                throw DBusException(DBUS_ERROR_NO_MEMORY, "Cannot read D-Bus signature");
            return sig.get();
        }

        void CopyValue(DBusMessageIter& source, DBusMessageIter& dest)
        {
            const int type = dbus_message_iter_get_arg_type(&source);
            if (dbus_type_is_basic(type))
            {
                DBusBasicValue value{};
                dbus_message_iter_get_basic(&source, &value);
                if (type == DBUS_TYPE_UNIX_FD && value.fd < 0)
                    throw DBusException(DBUS_ERROR_FAILED, "Cannot duplicate D-Bus file descriptor");
                const bool copied = dbus_message_iter_append_basic(&dest, type, &value);
                if (type == DBUS_TYPE_UNIX_FD)
                    close(value.fd); // get_basic and append_basic each duplicate the descriptor.
                if (!copied)
                    throw DBusException(DBUS_ERROR_NO_MEMORY, "Cannot copy D-Bus value");
                return;
            }

            DBusMessageIter child;
            dbus_message_iter_recurse(&source, &child);
            std::string signature;
            if (type == DBUS_TYPE_ARRAY)
                signature = CurrentSignature(source).substr(1); // Also works for empty arrays.
            else if (type == DBUS_TYPE_VARIANT)
                signature = CurrentSignature(child);

            DBusMessageIter out;
            if (!dbus_message_iter_open_container(&dest, type, signature.empty() ? nullptr : signature.c_str(), &out))
                throw DBusException(DBUS_ERROR_NO_MEMORY, "Cannot open D-Bus container");
            try
            {
                while (dbus_message_iter_get_arg_type(&child) != DBUS_TYPE_INVALID)
                {
                    CopyValue(child, out);
                    dbus_message_iter_next(&child);
                }
            }
            catch (...)
            {
                dbus_message_iter_abandon_container(&dest, &out);
                throw;
            }
            if (!dbus_message_iter_close_container(&dest, &out))
                throw DBusException(DBUS_ERROR_NO_MEMORY, "Cannot close D-Bus container");
        }
    }

    UnixFd::~UnixFd()
    {
        if (IsValid())
            close(_fd); // Never retry close on Linux, including EINTR.
    }

    UnixFd UnixFd::Adopt(const int fd)
    {
        if (fd < 0)
            throw std::invalid_argument("Cannot adopt a negative file descriptor");
        return UnixFd(fd);
    }

    UnixFd UnixFd::Duplicate(const int fd)
    {
        int copy;
        do
        {
            copy = fcntl(fd, F_DUPFD_CLOEXEC, 0);
        } while (copy < 0 && errno == EINTR);

        if (copy < 0)
            throw std::system_error(errno, std::generic_category(), "Cannot duplicate Unix file descriptor");

        return UnixFd(copy);
    }

    UnixFd::UnixFd(const UnixFd& other)
        : UnixFd(other.IsValid() ? Duplicate(other.Get()) : UnixFd{}) {}

    UnixFd& UnixFd::operator=(const UnixFd& other)
    {
        if (this != &other)
        {
            UnixFd copy(other);
            *this = std::move(copy);
        }
        return *this;
    }

    UnixFd& UnixFd::operator=(UnixFd&& other) noexcept
    {
        if (this != &other)
        {
            if (IsValid())
                close(_fd);
            _fd = other.Release();
        }
        return *this;
    }

    DBusVariant::ArrayPayload::ArrayPayload(DBusMessageIter& source)
        : message(dbus_message_new(DBUS_MESSAGE_TYPE_METHOD_RETURN), dbus_message_unref)
    {
        if (!message)
            throw DBusException(DBUS_ERROR_NO_MEMORY, "Cannot store D-Bus array");
        DBusMessageIter dest;
        dbus_message_iter_init_append(message.get(), &dest);
        CopyValue(source, dest);
    }

    void DBusVariant::ArrayPayload::append(DBusMessageIter& dest) const
    {
        DBusMessageIter source;
        dbus_message_iter_init(message.get(), &source);
        CopyValue(source, dest);
    }

    DBusVariant DBusVariant::ReadArray(DBusMessageIter& it)
    {
        DBusVariant result;
        result._signature = CurrentSignature(it);
        result._value = std::make_shared<ArrayPayload>(it);
        result._append = [](DBusMessageIter& dest, const std::any& value)
        {
            std::any_cast<const std::shared_ptr<ArrayPayload>&>(value)->append(dest);
        };
        dbus_message_iter_next(&it);
        return result;
    }

    // ObjectPath

    ObjectPath::ObjectPath(const char* path) :
        ObjectPath(path ? std::string_view(path) : throw std::invalid_argument("Invalid D-Bus ObjectPath: null"))
    {
    }

    ObjectPath::ObjectPath(const std::string_view path) :
        ObjectPath(std::string(path))
    {
    }

    ObjectPath::ObjectPath(std::string path)
    {
        if (!IsValid(path))
            throw std::invalid_argument("Invalid D-Bus ObjectPath: " + EscapeForLog(path));

        _path = std::move(path);
    }

    std::string_view ObjectPath::Leaf() const noexcept
    {
        if (_path == "/")
            return {};

        const auto pos = _path.find_last_of('/');
        return std::string_view{_path}.substr(pos + 1);
    }

    ObjectPath ObjectPath::Child(const std::string_view element) const
    {
        if (!IsValidElement(element))
            throw std::invalid_argument("Invalid ObjectPath element: " + std::string(element));

        if (_path == "/")
            return ObjectPath{"/" + std::string(element)};

        return ObjectPath{_path + "/" + std::string(element)};
    }

    ObjectPath ObjectPath::Parent() const
    {
        if (_path == "/")
            return *this;

        const auto pos = _path.find_last_of('/');
        if (pos == 0)
            return ObjectPath{"/"};

        return ObjectPath{_path.substr(0, pos)};
    }

    bool ObjectPath::IsValidElement(const std::string_view s) noexcept
    {
        if (s.empty()) return false;
        for (const char c : s)
        {
            if (!(IsAsciiAlnum(c) || c == '_'))
            {
                return false;
            }
        }
        return true;
    }

    bool ObjectPath::IsValid(const std::string_view path) noexcept
    {
        if (path.empty() || path.front() != '/') return false;
        if (path.size() > 1 && path.back() == '/') return false;
        if (path == "/") return true;

        std::size_t start = 1;
        while (start < path.size())
        {
            auto end = path.find('/', start);
            if (end == std::string::npos) end = path.size();
            if (!IsValidElement(std::string_view(path).substr(start, end - start)))
                return false;
            start = end + 1;
        }
        return true;
    }

    // InterfaceName

    InterfaceName::InterfaceName(std::string name)
    {
        if (!IsValid(name))
            throw std::invalid_argument("Invalid D-Bus InterfaceName: " + name);

        _name = std::move(name);
    }

    InterfaceName InterfaceName::Child(const std::string_view segment) const
    {
        if (!IsValidSegment(segment))
            throw std::invalid_argument("Invalid InterfaceName segment");

        return InterfaceName{_name + "." + std::string(segment)};
    }

    InterfaceName InterfaceName::Parent() const
    {
        const auto pos = _name.find_last_of('.');
        if (pos == std::string::npos)
            return *this;

        return InterfaceName{_name.substr(0, pos)};
    }

    bool InterfaceName::IsValidSegment(const std::string_view s) noexcept
    {
        if (s.empty()) return false;
        if (!(IsAsciiAlpha(s[0]) || s[0] == '_'))
            return false;

        for (const char c : s.substr(1))
        {
            if (!(IsAsciiAlnum(c) || c == '_'))
                return false;
        }
        return true;
    }

    bool InterfaceName::IsValid(const std::string& name) noexcept
    {
        std::size_t start = 0;
        while (start < name.size())
        {
            auto end = name.find('.', start);
            if (end == std::string::npos) end = name.size();
            if (!IsValidSegment(std::string_view(name).substr(start, end - start)))
                return false;
            start = end + 1;
        }
        return !name.empty();
    }

    // Connection

    Connection::Connection(const DBusBusType busType)
    {
        DBusError err;
        dbus_error_init(&err);
        _conn = dbus_bus_get(busType, &err);

        if (dbus_error_is_set(&err))
        {
            const auto errmsg = "Failed to connect to D-Bus bus: " + std::string(err.message ? err.message : "unknown");
            dbus_error_free(&err);
            if (_conn) dbus_connection_unref(_conn);
            throw DBusException(DBUS_ERROR_NO_MEMORY, errmsg);
        }

        if (!_conn)
            throw DBusException(DBUS_ERROR_NO_MEMORY, "Failed to connect to D-Bus bus.");
    }

    Connection::Connection(const std::string& peerAddress) : _peer(true)
    {
        DBusError error;
        dbus_error_init(&error);
        _conn = dbus_connection_open_private(peerAddress.c_str(), &error);
        if (!_conn)
        {
            const std::string message = error.message ? error.message : "Cannot open peer connection";
            dbus_error_free(&error);
            throw DBusException(DBUS_ERROR_FAILED, message);
        }
        dbus_connection_set_exit_on_disconnect(_conn, false);

        // open_private only opens the transport; authentication is still pending.
        // Finish the local authentication state with a bounded wait. DBusPeer
        // additionally verifies remote readiness with a method round trip.
        try
        {
            const auto deadline = std::chrono::steady_clock::now() +
                std::chrono::milliseconds(DBUS_DEFAULT_SAFE_TIMEOUT);

            while (!dbus_connection_get_is_authenticated(_conn))
            {
                const auto remaining = std::chrono::duration_cast<std::chrono::milliseconds>(
                    deadline - std::chrono::steady_clock::now()).count();
                if (remaining <= 0)
                    throw DBusException(DBUS_ERROR_TIMEOUT, "Timed out authenticating D-Bus peer " + peerAddress);
                if (!dbus_connection_read_write(_conn, static_cast<int>(std::min<int64_t>(remaining, 50))))
                    throw DBusException(DBUS_ERROR_DISCONNECTED, "D-Bus peer disconnected during authentication: " + peerAddress);
            }
        }
        catch (...)
        {
            dbus_connection_close(_conn);
            dbus_connection_unref(_conn);
            _conn = nullptr;
            throw;
        }
    }

    Connection::Connection(DBusConnection* conn)
    {
        if (!conn)
            throw DBusException(DBUS_ERROR_NO_MEMORY, "Failed to connect to D-Bus bus.");

        _conn = conn;
    }

    Connection::~Connection()
    {
        if (_conn)
        {
            if (_peer) dbus_connection_close(_conn);
            dbus_connection_unref(_conn);
        }
    }

    Connection::Connection(Connection&& other) noexcept : _conn(other._conn), _peer(other._peer)
    {
        other._conn = nullptr;
    }

    Connection& Connection::operator=(Connection&& other) noexcept
    {
        if (this != &other)
        {
            if (_conn)
            {
                if (_peer)
                    dbus_connection_close(_conn);
                dbus_connection_unref(_conn);
            }

            _conn = other._conn;
            _peer = other._peer;
            other._conn = nullptr;
        }

        return *this;
    }

    DBusConnection* Connection::GetRawConnection() const { return _conn; }

    bool Connection::CanSendUnixFd() const
    {
        return dbus_connection_can_send_type(GetRawConnection(), DBUS_TYPE_UNIX_FD);
    }

    void Connection::Register(Object* object)
    {
        auto [it, inserted] = _objectRegistry.emplace(
            object->GetPath(),
            object
        );

        if (!inserted)
            throw std::logic_error("Object already exists: " + object->GetPath().ToString());
    }

    void Connection::Unregister(const ObjectPath& object)
    {
        _objectRegistry.erase(object);
    }

    SignalSubscription Connection::SubscribeSignal(const std::string& busName,
                                                   const ObjectPath& path,
                                                   const InterfaceName& iface,
                                                   const std::string& method,
                                                   const SignalHandler& handler)
    {
        return SignalSubscription(*this, busName, SignalKey{ iface, method, path }, handler);
    }

    bool Connection::HandleMessage(const Message& msg)
    {
        if (msg.GetType() == DBUS_MESSAGE_TYPE_SIGNAL)
            return HandleSignal(msg);

        const auto path = msg.GetPath();
        if (!path.has_value())
            return false;

        const auto it = _objectRegistry.find(path.value());
        if (it == _objectRegistry.end())
            return false;

        return it->second->HandleMessage(msg);
    }

    void Connection::AddMatch(const std::string& rule) const
    {
        if (_peer)
            return;

        DBusError err;
        dbus_error_init(&err);

        dbus_bus_add_match(_conn, rule.c_str(), &err);

        if (dbus_error_is_set(&err))
        {
            const auto errmsg = "Failed to add match: " + std::string(err.message ? err.message : "unknown");
            dbus_error_free(&err);
            throw DBusException(DBUS_ERROR_MATCH_RULE_INVALID, errmsg);
        }
    }

    void Connection::RemoveMatch(const std::string& rule) const
    {
        if (_peer)
            return;

        DBusError err;
        dbus_error_init(&err);

        dbus_bus_remove_match(_conn, rule.c_str(), &err);

        if (dbus_error_is_set(&err))
        {
            const auto errmsg = "Failed to remove match: " + std::string(err.message ? err.message : "unknown");
            dbus_error_free(&err);
            throw DBusException(DBUS_ERROR_MATCH_RULE_INVALID, errmsg);
        }
    }

    void Connection::AcquireName(const std::string& name, const unsigned int flags) const
    {
        DBusError err;
        dbus_error_init(&err);

        const int ret = dbus_bus_request_name(_conn, name.c_str(), flags, &err);

        if (dbus_error_is_set(&err))
        {
            const std::string message = err.message ? err.message : "unknown error";
            dbus_error_free(&err);
            throw DBusException(DBUS_ERROR_FAILED, "D-Bus error: " + message);
        }

        if (ret != DBUS_REQUEST_NAME_REPLY_PRIMARY_OWNER)
        {
            // ret indicates failure but error might not be set
            throw DBusException(DBUS_ERROR_FAILED,
                "Failed to acquire D-Bus name (return code: " + std::to_string(ret) + ")");
        }
    }

    void Connection::Flush() const
    {
        dbus_connection_flush(_conn);
    }

    int Connection::GetUnixFd() const
    {
        int dbus_fd;
        dbus_connection_get_unix_fd(_conn, &dbus_fd);
        return dbus_fd;
    }

    uid_t Connection::GetUnixUser(const std::string& sender) const
    {
        DBusError error;
        dbus_error_init(&error);
        const uid_t senderUid = dbus_bus_get_unix_user(_conn, sender.c_str(), &error);
        if (dbus_error_is_set(&error))
        {
            const std::string errmsg = std::string("Failed to get UID for sender ") + sender +
                ": " + (error.message ? error.message : "unknown");
            dbus_error_free(&error);
            throw DBusException(DBUS_ERROR_ACCESS_DENIED, errmsg);
        }

        return senderUid;
    }

    bool Connection::ReadWrite(const int timeoutMilliseconds) const
    {
        return dbus_connection_read_write(_conn, timeoutMilliseconds);
    }

    std::optional<Message> Connection::PopMessage() const
    {
        const auto msg = dbus_connection_pop_message(_conn);
        if (!msg)
        {
            return {};
        }

        return Message{msg};
    }

    bool Connection::HandleSignal(const Message& msg)
    {
        const auto iface = msg.GetInterface();
        if (!iface.has_value())
            return false;

        const SignalKey key
        {
            iface.value(),
            msg.GetMember(),
            msg.GetPath()
        };

        const auto it = _signalHandlers.find(key);
        if (it == _signalHandlers.end())
            return false;

        // A callback may remove subscriptions (including itself) or add others.
        const auto handlers = it->second;
        for (const auto& handler : handlers)
        {
            if (!handler || !*handler)
                continue;

            const auto callback = *handler;
            try
            {
                callback(msg);
            }
            catch (const std::exception&) {} // TODO: Proper exception handling
        }

        return true;
    }

    // SignalSubscription

    SignalSubscription::SignalSubscription(Connection& conn,
                                           const std::string& busName,
                                           Connection::SignalKey key,
                                           SignalHandler handler) :
                                           _conn(conn),
                                           _key(std::move(key))
    {
        _match = std::format(
            "type='signal',{}{}interface='{}',member='{}'",
            busName.empty() ? "" : std::format("sender='{}',", busName),
            _key.path.has_value() ? std::format("path='{}',", _key.path.value().ToString()) : "",
            _key.interface.ToString(),
            _key.member
        );

        // Bus match rules follow well-known names, but messages carry unique
        // senders. Filter locally too: another subscription may admit the same
        // signal from a different service into this connection's queue.
        if (!_conn._peer && !busName.empty())
        {
            if (!dbus_validate_bus_name(busName.c_str(), nullptr))
                throw DBusException(DBUS_ERROR_INVALID_ARGS, "Invalid signal bus name");

            auto owner = std::make_shared<std::string>(busName);
            if (busName.front() != ':' && busName != DBUS_SERVICE_DBUS)
            {
                // Install the watch before querying so changes during setup
                // are queued and applied in bus order by normal dispatch.
                _ownerSubscription = std::make_unique<SignalSubscription>(
                    _conn.SubscribeSignal(
                        DBUS_SERVICE_DBUS,
                        ObjectPath(DBUS_PATH_DBUS),
                        InterfaceName(DBUS_INTERFACE_DBUS),
                        "NameOwnerChanged",
                        [owner, busName](const Message& msg)
                        {
                            const auto [name, oldOwner, newOwner] =
                                msg.GetArgs<std::string, std::string, std::string>();
                            if (name == busName)
                                *owner = newOwner;
                        }
                    )
                );

                auto query = Message::CreateMethodCall(
                    DBUS_SERVICE_DBUS,
                    ObjectPath(DBUS_PATH_DBUS),
                    InterfaceName(DBUS_INTERFACE_DBUS),
                    "GetNameOwner"
                );
                query.SetArgs(busName);

                try
                {
                    *owner = std::get<0>(query.SendWithReply(_conn).GetArgs<std::string>());
                }
                catch (const DBusException& error)
                {
                    if (error.GetCode() != DBUS_ERROR_NAME_HAS_NO_OWNER)
                        throw;
                    owner->clear();
                }
            }

            handler = [owner, callback = std::move(handler)](const Message& msg)
            {
                if (!owner->empty() && msg.GetSender() == *owner)
                    callback(msg);
            };
        }

        auto callback = std::make_shared<SignalHandler>(std::move(handler));
        // Each subscription owns one reference to its exact bus match rule.
        // The bus reference-counts identical rules.
        AddMatchRule();
        try
        {
            auto& list = _conn._signalHandlers[_key];
            _index = list.size();
            list.push_back(std::move(callback));
        }
        catch (...)
        {
            try { RemoveMatchRule(); } catch (const DBusException&) {}
            throw;
        }
    }

    SignalSubscription::~SignalSubscription()
    {
        if (!_active) return;

        const auto it = _conn._signalHandlers.find(_key);
        if (it != _conn._signalHandlers.end())
        {
            auto& list = it->second;

            // Invalidate snapshots held by an in-progress dispatch as well.
            *list[_index] = nullptr;
            list[_index].reset();

            if (std::all_of(list.begin(), list.end(), [](const auto& f) { return !f; }))
                _conn._signalHandlers.erase(it);
        }

        // Cleanup must also be safe after the bus has disconnected.
        try { RemoveMatchRule(); } catch (const DBusException&) {}
    }

    SignalSubscription::SignalSubscription(SignalSubscription&& other) noexcept
        : _conn(other._conn),
          _key(std::move(other._key)),
          _index(other._index),
          _match(std::move(other._match)),
          _active(other._active),
          _ownerSubscription(std::move(other._ownerSubscription))
    {
        other._active = false;
    }

    void SignalSubscription::AddMatchRule() const
    {
        _conn.AddMatch(_match);
    }

    void SignalSubscription::RemoveMatchRule() const
    {
        _conn.RemoveMatch(_match);
    }

    SignalSubscription Proxy::SubscribeOwnerChanged(
        std::function<void(const std::string&, const std::string&)> handler) const
    {
        if (_busName.empty() || !dbus_bus_get_unique_name(_conn.GetRawConnection()))
            throw DBusException(DBUS_ERROR_INVALID_ARGS, "Owner changes require a bus destination");

        return _conn.SubscribeSignal(
            DBUS_SERVICE_DBUS,
            ObjectPath(DBUS_PATH_DBUS),
            InterfaceName(DBUS_INTERFACE_DBUS),
            "NameOwnerChanged",
            [busName = _busName, handler = std::move(handler)](const Message& msg)
            {
                const auto [name, oldOwner, newOwner] =
                    msg.GetArgs<std::string, std::string, std::string>();
                if (name == busName)
                    handler(oldOwner, newOwner);
            }
        );
    }

    // Message

    Message::Message(DBusMessage* msg)
    {
        if (!msg)
            throw DBusException(DBUS_ERROR_NO_MEMORY, "Null D-Bus message.");

        _msg = msg;
    }

    Message::~Message()
    {
        if (_msg)
            dbus_message_unref(_msg);
    }

    Message::Message(Message&& other) noexcept : _msg(other._msg)
    {
        other._msg = nullptr;
    }

    Message& Message::operator=(Message&& other) noexcept
    {
        if (this != &other)
        {
            if (_msg) dbus_message_unref(_msg);
            _msg = other._msg;
            other._msg = nullptr;
        }
        return *this;
    }

    DBusMessage* Message::GetRawMessage() const { return _msg; }

    Message Message::SendWithReply(const Connection& conn, const int timeoutMilliseconds) const
    {
        if (dbus_message_contains_unix_fds(_msg) && !conn.CanSendUnixFd())
            throw DBusException(DBUS_ERROR_NOT_SUPPORTED, "Connection cannot send Unix file descriptors");

        DBusError err;
        dbus_error_init(&err);

        DBusMessage* reply = dbus_connection_send_with_reply_and_block(
            conn.GetRawConnection(),
            _msg,
            timeoutMilliseconds < 1 ? DBUS_DEFAULT_SAFE_TIMEOUT : timeoutMilliseconds,
            &err
        );

        if (dbus_error_is_set(&err))
        {
            const std::string code = err.name ? err.name : DBUS_ERROR_FAILED;

            // Include routing details, never argument values (which may contain passwords).
            const auto iface = GetInterface();
            const auto path = GetPath();
            const auto errmsg = std::format("Call {}.{} at {} failed: {}",
                iface ? iface->ToString() : "", GetMember(),
                path ? path->ToString() : "", err.message ? err.message : "unknown");

            dbus_error_free(&err);
            if (reply)
                dbus_message_unref(reply);

            throw DBusException(code.c_str(), errmsg);
        }

        if (!reply)
        {
            throw DBusException(DBUS_ERROR_NO_REPLY, "No reply");
        }

        return Message{reply};
    }

    void Message::SendWithReplyIgnore(const Connection& conn, const int timeoutMilliseconds) const
    {
        // We call SendWithReply but discard the result
        // The destructor will clean up the reply message
        [[maybe_unused]] const auto reply = SendWithReply(conn, timeoutMilliseconds);
    }

    void Message::Send(const Connection& conn) const
    {
        if (dbus_message_contains_unix_fds(_msg) && !conn.CanSendUnixFd())
            throw DBusException(DBUS_ERROR_NOT_SUPPORTED, "Connection cannot send Unix file descriptors");

        if (const auto result = dbus_connection_send(conn.GetRawConnection(), _msg, nullptr); !result)
        {
            throw DBusException(DBUS_ERROR_FAILED, "Send failed");
        }
    }

    int Message::GetType() const
    {
        return dbus_message_get_type(_msg);
    }

    std::string Message::GetSender() const
    {
        const auto sender = dbus_message_get_sender(_msg);
        return sender ? sender : "";
    }

    std::optional<InterfaceName> Message::GetInterface() const
    {
        const auto iface = dbus_message_get_interface(_msg);
        return iface ? std::make_optional(InterfaceName(iface)) : std::nullopt;
    }

    std::string Message::GetMember() const
    {
        const auto member = dbus_message_get_member(_msg);
        return member ? member : "";
    }

    std::optional<ObjectPath> Message::GetPath() const
    {
        const auto path = dbus_message_get_path(_msg);
        return path ? std::make_optional(ObjectPath(path)) : std::nullopt;
    }

    Message Message::CreateMethodCall(const std::string& busName,
                                      const ObjectPath& path,
                                      const InterfaceName& iface,
                                      const std::string& method)
    {
        DBusMessage* msg = dbus_message_new_method_call(
            busName.empty() ? nullptr : busName.c_str(),
            path.ToString().c_str(),
            iface.ToString().c_str(),
            method.c_str()
        );

        if (!msg)
            throw DBusException(DBUS_ERROR_NO_MEMORY, "Failed to allocate D-Bus message.");

        return Message{msg};
    }

    Message Message::CreateMethodReturn(const Message& methodCall)
    {
        DBusMessage* msg = dbus_message_new_method_return(methodCall.GetRawMessage());

        if (!msg)
            throw DBusException(DBUS_ERROR_NO_MEMORY, "Failed to allocate D-Bus message.");

        return Message{msg};
    }

    Message Message::CreateSignal(const ObjectPath& path, const InterfaceName& iface, const std::string& name)
    {
        DBusMessage* msg = dbus_message_new_signal(path.ToString().c_str(), iface.ToString().c_str(), name.c_str());

        if (!msg)
            throw DBusException(DBUS_ERROR_NO_MEMORY, "Failed to allocate D-Bus message.");

        return Message{msg};
    }

    Message Message::CreateError(const Message& replyTo, const std::string& errorName, const std::string& errorMessage)
    {
        DBusMessage* msg = dbus_message_new_error(replyTo.GetRawMessage(), errorName.c_str(), errorMessage.c_str());

        if (!msg)
            throw DBusException(DBUS_ERROR_NO_MEMORY, "Failed to allocate D-Bus message.");

        return Message{msg};
    }

    // Object

    Object::Object(Connection& connection, ObjectPath path) : _connection(connection), _path(std::move(path))
    {
        _connection.Register(this);
    }

    Object::~Object()
    {
        _connection.Unregister(GetPath());
    }

    Interface& Object::CreateInterface(const InterfaceName& name)
    {
        auto [it, inserted] = _interfaces.emplace(
            name,
            std::make_unique<Interface>(*this, name)
        );

        if (!inserted)
            throw std::logic_error("Interface already exists: " + name.ToString());

        return *it->second;
    }

    bool Object::HandleMessage(const Message& msg)
    {
        const auto& iface = msg.GetInterface();
        if (!iface.has_value())
            return false;

        if (iface.value().ToString() == "org.freedesktop.DBus.Properties")
        {
            return DispatchExceptionHandler(_connection, msg, [&]
            {
                return DispatchProperties(msg);
            });
        }

        /*if (iface == "org.freedesktop.DBus.Introspectable")
            return DispatchIntrospection(msg);*/

        const auto it = _interfaces.find(iface.value());
        if (it == _interfaces.end())
            return false;

        return DispatchExceptionHandler(_connection, msg, [&]
        {
            return it->second->Dispatch(_connection, msg);
        });
    }

    ObjectPath Object::GetPath() const { return _path; }

    bool Object::DispatchProperties(const Message& msg)
    {
        std::string property;

        if (msg.GetMember() == "Get")
        {
            const auto args = msg.GetArgs<std::string, std::string>();
            const auto targetInterface = InterfaceName(std::get<0>(args));
            property = std::get<1>(args);

            const auto iface = _interfaces.find(targetInterface);
            if (iface == _interfaces.end())
                throw DBusException(DBUS_ERROR_UNKNOWN_INTERFACE, "Unknown interface");

            iface->second->HandleGetProperty(_connection, msg, targetInterface, property);
            return true;
        }

        if (msg.GetMember() == "Set")
        {
            const auto args = msg.GetArgs<std::string, std::string, DBusVariant>();
            const auto targetInterface = InterfaceName(std::get<0>(args));
            property = std::get<1>(args);

            const auto iface = _interfaces.find(targetInterface);
            if (iface == _interfaces.end())
                throw DBusException(DBUS_ERROR_UNKNOWN_INTERFACE, "Unknown interface");

            iface->second->HandleSetProperty(_connection, msg, targetInterface, property);
            return true;
        }

        if (msg.GetMember() == "GetAll")
        {
            const auto args = msg.GetArgs<std::string>();
            const auto targetInterface = InterfaceName(std::get<0>(args));

            const auto iface = _interfaces.find(targetInterface);
            if (iface == _interfaces.end())
                throw DBusException(DBUS_ERROR_UNKNOWN_INTERFACE, "Unknown interface");

            iface->second->HandleGetAllProperties(_connection, msg, targetInterface);
            return true;
        }

        return false;
    }

    // Interface

    Interface::Interface(const Object& obj, InterfaceName name) : _name(std::move(name)), _object(obj) {}

    bool Interface::Dispatch(const Connection& conn, const Message& msg)
    {
        const auto it = _methods.find(msg.GetMember());
        if (it == _methods.end())
        {
            return false;
        }

        if (const auto sender = msg.GetSender(); sender.empty())
        {
            throw DBusException(DBUS_ERROR_ACCESS_DENIED, "No sender");
        }

        it->second(msg);
        return true;
    }

    void Interface::HandleGetProperty(const Connection& conn,
                                      const Message& msg,
                                      const InterfaceName& iface,
                                      const std::string& name)
    {
        if (iface != _name)
            throw DBusException(DBUS_ERROR_UNKNOWN_INTERFACE, "Unknown interface");

        const auto it = _properties.find(name);
        if (it == _properties.end() || !it->second.getter)
            throw DBusException(DBUS_ERROR_UNKNOWN_PROPERTY, "Unknown property");

        Message reply = Message::CreateMethodReturn(msg);
        it->second.getter(reply);
        reply.Send(conn);
    }

    void Interface::HandleSetProperty(const Connection& conn,
                                      const Message& msg,
                                      const InterfaceName& iface,
                                      const std::string& name)
    {
        if (iface != _name)
            throw DBusException(DBUS_ERROR_UNKNOWN_INTERFACE, "Unknown interface");

        const auto it = _properties.find(name);
        if (it == _properties.end() || !it->second.setter)
            throw DBusException(DBUS_ERROR_UNKNOWN_PROPERTY, "Unknown property");

        it->second.setter(msg);
        Message::CreateMethodReturn(msg).Send(conn);
    }

    void Interface::HandleGetAllProperties(const Connection& conn,
                                           const Message& msg,
                                           const InterfaceName& iface)
    {
        if (iface != _name)
            throw DBusException(
                DBUS_ERROR_UNKNOWN_INTERFACE,
                "Unknown interface"
            );

        std::map<std::string, DBusVariant> values;

        for (auto& [propName, prop] : _properties)
        {
            if (!prop.getter)
                continue;

            auto temp = Message::CreateMethodReturn(msg);
            prop.getter(temp);

            auto [arg] = temp.GetArgs<DBusVariant>();
            values.emplace(propName, std::move(arg));
        }

        auto reply = Message::CreateMethodReturn(msg);
        reply.SetArgs(values);
        reply.Send(conn);
    }


    InterfaceName Interface::GetName() const { return _name; }

    const Object& Interface::GetObject() const { return _object; }

}
