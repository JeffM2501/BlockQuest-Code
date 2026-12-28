BlockQuest server {version}

This folder is the whole server. It needs no BlockQuest source code.

WINDOWS
  Server.exe --name "My Server"
LINUX (Ubuntu 24.04 or as new: glibc 2.39)
  sudo apt install libcurl4t64 ca-certificates
  ./Server --name "My Server"

  Players reach it on UDP port 27015 (--port N for another). Ctrl+C saves and stops it.
  "help" in its window lists the commands.

ITS FILES
  The world, the logs and the crash reports go into the folder "data" beside the
  program. --cache DIR moves all of it, --data-dir DIR only the world.
  Back up the world, and server_identity.key with it: that key is what players'
  games know the server by. Keep it private.

A NEW VERSION
  Stop the server and copy the new files over the old ones. "data" isn't in the
  package, so it stays. Make a backup first: an older server can't read a world
  that a newer one has opened. The game and the server must be of the same release.

ON THE INTERNET, WITH SIGN-IN
  Set BQ_SERVER_SECRET, and add --master-url and --public-host. How to do it, and
  how to run it as a service, is in docs/SERVER_OPERATIONS.md of the source code.

Licences of the parts made by others: LICENSES.txt
