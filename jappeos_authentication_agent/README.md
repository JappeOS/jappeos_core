# JappeOS Authentication Agent

The user service registers a Polkit listener for each graphical user login.
The desktop can present the pending conversations over the session bus using
[org.jappeos.Authentication1](data/dbus-1/interfaces/org.jappeos.Authentication1.xml).
Polkit and its helper perform verification. No graphical frontend is included.

**Use an isolated JappeOS development VM.** Session bus caller restrictions are
still pending. Applications on the same user bus can inspect, answer or cancel
other requests. The login ID allows routing across seats but provides no access control.

## Build and test

Use CMake 3.31 or newer, C++20, pkg-config, and the development files for
libdbus, GLib/GIO, libsystemd and Polkit (agent and GObject). CMake fetches
jappeos_daemon_core. The test suite also needs dbus-run-session, Python 3,
dbus-python and PyGObject.

```sh
cmake -S . -B build -DCMAKE_INSTALL_PREFIX=/usr -DBUILD_TESTING=ON
cmake --build build
ctest --test-dir build --output-on-failure
DESTDIR="$PWD/stage" cmake --install build
```

Install the staged tree into the VM image with Polkit and its authentication
helper installed. The user unit is pulled in by graphical-session.target.
Do not start a competing Polkit listener for the same login.

## Desktop integration

Subscribe to SessionAdded and SessionRemoved, then reconcile GetSessions
with the local list. Rebuild the list when the bus name changes owner.
Use the owner's unique bus name for replies and discard old prompts on disconnect.
Read session properties with org.freedesktop.DBus.Properties.GetAll and follow
PropertiesChanged. Only present prompts for the current LoginSessionId.
Treat all action and prompt text as plain text.

Select an offered canonical identity when prompted. A single identity is
selected automatically. Send the current PromptId with each response and
hide input unless EchoOn is true. Never pass answers on a command line.
There are three attempts and a two-minute inactivity timeout per input step.
Completed precedes SessionRemoved. Only Polkit can grant authorization.

## Testing in a VM

1. Check `systemctl --user status jappeos-authentication-agent.service` in a graphical login.
2. In a terminal, run `pkcheck --action-id org.freedesktop.policykit.exec --process "$$" --allow-user-interaction`
   or choose another installed action requiring authentication. This checks permission without executing the action.
3. In a second terminal run `python3 tests/prompt_client.py` to list pending requests.
   Run it again with the matching object path as the sole argument. Verify the action
   and identity before entering a test account response. Use Ctrl+C at a prompt to cancel.
4. Verify the exit status of pkcheck for success, failure and cancellation.
   Repeat with a second login of the same UID and check routing, logout cleanup
   and recovery after restarting the agent or Polkit.
