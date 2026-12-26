"""Integration tests launched with dbus-run-session. No host authority or helper is used."""

import os
import subprocess
import sys
import time
import xml.etree.ElementTree as ET
from pathlib import Path

import dbus
import dbus.service
from dbus.mainloop.glib import DBusGMainLoop
from gi.repository import GLib

NAME = "org.jappeos.Authentication1"
SESSION = NAME + ".Session"
ROOT = "/org/jappeos/Authentication1"
POLKIT = "org.freedesktop.PolicyKit1"
AUTHORITY = POLKIT + ".Authority"
AGENT = POLKIT + ".AuthenticationAgent"
PROPERTIES = "org.freedesktop.DBus.Properties"
XML = ET.parse(Path(__file__).parents[1] / "data/dbus-1/interfaces" / (NAME + ".xml"))

DBusGMainLoop(set_as_default=True)
if len(sys.argv) == 3:
    os.environ["DBUS_SYSTEM_BUS_ADDRESS"] = os.environ["DBUS_SESSION_BUS_ADDRESS"]
    os.execvp("dbus-run-session", ["dbus-run-session", "--", sys.executable, *sys.argv, "private"])

bus = dbus.SessionBus()
system = dbus.SystemBus()
signals = []


def wait(condition):
    deadline = time.monotonic() + 9
    context = GLib.MainContext.default()
    while time.monotonic() < deadline:
        while context.pending():
            context.iteration(False)
        if condition():
            return
        time.sleep(0.01)
    raise AssertionError(f"Timed out on {condition}, signals={signals}")


def call(path, interface, name, signature="", *args):
    message = dbus.lowlevel.MethodCallMessage(NAME, path, interface, name)
    message.append(*args, signature=signature)
    reply = bus.send_message_with_reply_and_block(message, 2)
    if interface != PROPERTIES:
        method = XML.find(f"interface[@name='{interface}']/method[@name='{name}']")
        assert method is not None
        assert signature == "".join(a.get("type") for a in method.findall("arg[@direction='in']"))
        assert reply.get_signature() == "".join(a.get("type") for a in method.findall("arg[@direction='out']"))
    return reply.get_args_list()


def expect_error(name, *args):
    try:
        call(*args)
    except dbus.DBusException as error:
        assert error.get_dbus_name() == name, error
    else:
        raise AssertionError(f"Missing error {name}")


def sessions():
    return call(ROOT, NAME, "GetSessions")[0]


def status(path):
    return call(path, PROPERTIES, "GetAll", "s", SESSION)[0]


def respond(path, prompt, answer):
    call(path, SESSION, "Respond", "ts", prompt, answer)


def startup(process):
    assert not sessions()
    assert process.poll() is None


def conversations(process):
    paths = sessions()
    assert paths == [f"{ROOT}/Session/{i}" for i in range(1, 6)]
    first, second, third, fourth, timeout = paths
    snapshot = status(first)
    schema = XML.find(f"interface[@name='{SESSION}']")
    assert snapshot.keys() == {p.get("name") for p in schema.findall("property")}
    for prop in schema.findall("property"):
        value = snapshot[prop.get("name")]
        # GetAll wraps each value in a variant. Inspect its actual wire type.
        if isinstance(value, dbus.Array):
            signature = "a" + value.signature
        elif isinstance(value, dbus.Dictionary):
            signature = "a{" + value.signature + "}"
        else:
            signature = dbus.lowlevel.Message.guess_signature(type(value)(value))
        assert signature == prop.get("type"), (prop.get("name"), signature)
    assert snapshot["Details"] == {"test": "value"}
    assert snapshot["SelectedIdentity"] == "unix-user:1"
    assert snapshot["Prompt"] == "Password" and not snapshot["EchoOn"]
    assert snapshot["LoginSessionId"] == "1"
    assert status(fourth)["State"] == "selecting-identity"
    assert len(status(fourth)["Identities"]) == 2

    errors = NAME + ".Error."
    expect_error("org.freedesktop.DBus.Error.InvalidArgs", ROOT, NAME, "GetSessions", "s", "extra")
    expect_error(errors + "InvalidState", fourth, SESSION, "Respond", "ts", 0, "x")
    expect_error(errors + "InvalidIdentity", fourth, SESSION, "SelectIdentity", "s", "unix-user:0")
    call(fourth, SESSION, "SelectIdentity", "s", "unix-user:2")
    expect_error(errors + "InvalidState", fourth, SESSION, "SelectIdentity", "s", "unix-user:1")
    assert status(fourth)["SelectedIdentity"] == "unix-user:2"

    for invalid in ("one\ntwo", "x" * 4096):
        expect_error("org.freedesktop.DBus.Error.InvalidArgs", first, SESSION, "Respond", "ts", 1, invalid)
    respond(first, 1, "next")
    snapshot = status(first)
    assert snapshot["EchoOn"] and snapshot["Prompt"] == "Code" and snapshot["PromptId"] == 2
    assert snapshot["InfoMessage"] == "Second step"
    expect_error(errors + "InvalidPrompt", first, SESSION, "Respond", "ts", 1, "stale")
    respond(first, 2, "ok")
    for prompt in range(1, 4):
        respond(second, prompt, "test-secret")
        if prompt < 3:
            wait(lambda: status(second)["PromptId"] == prompt + 1)
            assert status(second)["AttemptsRemaining"] == 3 - prompt
            assert status(second)["ErrorMessage"] == "Rejected"
    respond(third, 1, "cancel")
    call(fourth, SESSION, "Cancel")
    wait(lambda: not sessions())
    wait(lambda: sum(member == "SessionRemoved" for _, member, _ in signals) == 5)
    for path, result in zip(paths, ["succeeded", "failed", "cancelled", "cancelled", "cancelled"]):
        completed = (path, "Completed", [result])
        removed = (ROOT, "SessionRemoved", [path])
        assert signals.count(completed) == signals.count(removed) == 1
        assert signals.index(completed) < signals.index(removed)
    assert any(member == "PropertiesChanged" and args[1].get("PromptId") == 2
               for _, member, args in signals)


class Authority(dbus.service.Object):
    def __init__(self):
        super().__init__(system, "/org/freedesktop/PolicyKit1/Authority")
        self.listeners = {}
        self.reject_once = True
        self.errors = []
        system.request_name(POLKIT)

    @dbus.service.method(AUTHORITY, in_signature="(sa{sv})ss", out_signature="", sender_keyword="sender")
    def RegisterAuthenticationAgent(self, subject, locale, path, sender):
        if self.reject_once:
            self.reject_once = False
            raise dbus.exceptions.DBusException("Busy", name=POLKIT + ".Error.Failed")
        assert subject[0] == "unix-session"
        login = subject[1]["session-id"]
        assert login not in self.listeners
        self.listeners[login] = (sender, path)

    @dbus.service.method(AUTHORITY, in_signature="(sa{sv})ssa{sv}", out_signature="", sender_keyword="sender")
    def RegisterAuthenticationAgentWithOptions(self, subject, locale, path, options, sender):
        self.RegisterAuthenticationAgent(subject, locale, path, sender)

    @dbus.service.method(AUTHORITY, in_signature="(sa{sv})s", out_signature="")
    def UnregisterAuthenticationAgent(self, subject, path):
        login = subject[1]["session-id"]
        if login in self.listeners and self.listeners[login][1] == path:
            del self.listeners[login]

    def begin(self, login, cookie):
        proxy = dbus.Interface(system.get_object(*self.listeners[login], introspect=False), AGENT)
        # Multiple identities hold the real listener at selection without launching PAM.
        identities = dbus.Array([("unix-user", {"uid": dbus.UInt32(uid)}) for uid in (0, 1)],
                                signature="(sa{sv})")
        proxy.BeginAuthentication("org.example.test", "Test", "", dbus.Dictionary({}, signature="ss"),
                                  cookie, identities, reply_handler=lambda: self.errors.append("unexpected success"),
                                  error_handler=lambda e: self.errors.append(e.get_dbus_name()))
        return proxy


def registration(process):
    authority = Authority()
    wait(lambda: not authority.reject_once)
    assert not sessions()
    wait(lambda: "c1" in authority.listeners)
    process.stdin.write(b"+")
    process.stdin.flush()
    wait(lambda: "c2" in authority.listeners)
    assert authority.listeners["c1"][1] != authority.listeners["c2"][1]
    proxy = authority.begin("c1", "private-cookie-1")
    wait(lambda: len(sessions()) == 1)
    first = sessions()[0]
    assert status(first)["LoginSessionId"] == "c1"
    assert "private-cookie" not in repr(status(first))
    wait(lambda: (ROOT, "SessionAdded", [first]) in signals)
    authority.begin("c2", "private-cookie-2")
    wait(lambda: len(sessions()) == 2)
    proxy.CancelAuthentication("private-cookie-1")
    wait(lambda: len(authority.errors) == 1)
    assert authority.errors == [POLKIT + ".Error.Cancelled"]
    wait(lambda: len(sessions()) == 1)
    assert status(sessions()[0])["LoginSessionId"] == "c2"
    process.stdin.write(b"-")
    process.stdin.flush()
    wait(lambda: "c2" not in authority.listeners and not sessions())
    authority.begin("c1", "private-cookie-3")
    wait(lambda: len(sessions()) == 1)
    system.release_name(POLKIT)
    authority.listeners.clear()
    wait(lambda: not sessions())
    system.request_name(POLKIT)
    wait(lambda: "c1" in authority.listeners)
    authority.begin("c1", "private-cookie-4")
    wait(lambda: len(sessions()) == 1)
    process.terminate()
    wait(lambda: process.poll() is not None)
    assert not authority.listeners


def record(*args, path, member):
    if path.startswith(ROOT):
        signals.append((path, member, list(args)))


bus.add_signal_receiver(record, path_keyword="path", member_keyword="member")
env = dict(os.environ, G_DEBUG="fatal-criticals")
command = [sys.argv[1]] if sys.argv[2] == "startup" else sys.argv[1:3]
with subprocess.Popen(command, stdin=subprocess.PIPE, stdout=subprocess.PIPE,
                      stderr=subprocess.STDOUT, env=env) as daemon:
    try:
        wait(lambda: bus.name_has_owner(NAME))
        {"startup": startup, "conversations": conversations, "registration": registration}[sys.argv[2]](daemon)
    finally:
        if daemon.poll() is None:
            daemon.terminate()
        try:
            output = daemon.communicate(timeout=3)[0]
        except subprocess.TimeoutExpired:
            daemon.kill()
            output = daemon.communicate()[0]
        assert b"test-secret" not in output and b"private-cookie" not in output
        print(output.decode())
        assert daemon.returncode == 0
