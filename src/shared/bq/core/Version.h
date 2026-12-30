#ifndef BQ_CORE_VERSION_H
#define BQ_CORE_VERSION_H
// The game's version: change it here and nowhere else. The programs, Client.exe's file properties
// and the names of the packages (scripts/package.ps1, package.sh) all read these three lines.
// The resource compiler reads this file too, so it holds nothing but macros.

#define BQ_VERSION_MAJOR 0
#define BQ_VERSION_MINOR 17
#define BQ_VERSION_PATCH 3

#define BQ_VERSION_TEXT2(x) #x
#define BQ_VERSION_TEXT(x) BQ_VERSION_TEXT2(x)
#define BQ_VERSION BQ_VERSION_TEXT(BQ_VERSION_MAJOR) "." BQ_VERSION_TEXT(BQ_VERSION_MINOR) "." BQ_VERSION_TEXT(BQ_VERSION_PATCH)

#endif
