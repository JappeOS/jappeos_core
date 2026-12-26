"""Interactive test client for a single pending request in a JappeOS VM."""

import getpass
import os
import sys
import warnings

import dbus
from dbus.mainloop.glib import DBusGMainLoop
from gi.repository import GLib

NAME = "org.jappeos.Authentication1"
SESSION = NAME + ".Session"
ROOT = "/org/jappeos/Authentication1"


def main():
    if not sys.stdin.isatty() or not os.getenv("XDG_SESSION_ID"):
        sys.exit("Run from a terminal in the graphical login being tested.")
    warnings.simplefilter("error", getpass.GetPassWarning)
    DBusGMainLoop(set_as_default=True)
    bus = dbus.SessionBus()
    owner = bus.get_name_owner(NAME)
    manager = dbus.Interface(bus.get_object(owner, ROOT, introspect=False), NAME)
    requests = {}
    for path in manager.GetSessions():
        obj = bus.get_object(owner, path, introspect=False)
        props = dbus.Interface(obj, "org.freedesktop.DBus.Properties")
        state = props.GetAll(SESSION, timeout=2)
        if state["LoginSessionId"] == os.environ["XDG_SESSION_ID"]:
            requests[path] = (dbus.Interface(obj, SESSION), props)
            print(path, state["ActionId"], state["Message"])

    if len(sys.argv) != 2 or sys.argv[1] not in requests:
        sys.exit("Pass one listed object path as the argument to answer that request.")

    path = sys.argv[1]
    session, props = requests[path]
    loop = GLib.MainLoop()
    previous = None

    def update():
        nonlocal previous
        try:
            step = (state["State"], state["PromptId"])
            if step == previous:
                return
            previous = step
            if state["State"] == "selecting-identity":
                for identifier, name in state["Identities"]:
                    print(identifier, name)
                session.SelectIdentity(input("Identity ID > "))
            elif state["State"] == "waiting-for-response":
                print(state["SelectedIdentity"], state["InfoMessage"], state["ErrorMessage"])
                read = input if state["EchoOn"] else getpass.getpass
                session.Respond(dbus.UInt64(int(state["PromptId"])), read(state["Prompt"] + " "))
            elif state["State"] in ("failed", "cancelled", "succeeded"):
                loop.quit()
        except (KeyboardInterrupt, EOFError):
            loop.quit()
            session.Cancel(timeout=2)
        except dbus.DBusException as error:
            print(error.get_dbus_name())
            loop.quit()

    def completed(result):
        print(result)
        loop.quit()

    # Schedule input after subscribing so a transition can't be missed.
    def changed(interface, updates, invalidated):
        if interface == SESSION:
            state.update(updates)
            GLib.idle_add(update)

    props.connect_to_signal("PropertiesChanged", changed)
    session.connect_to_signal("Completed", completed)
    bus.watch_name_owner(owner, lambda name: None if name else loop.quit())
    state = props.GetAll(SESSION, timeout=2)
    GLib.idle_add(update)
    loop.run()


if __name__ == "__main__":
    main()
