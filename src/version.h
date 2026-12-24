#pragma once

// xmr Version Information
// The one place the version is set: change these three numbers. The About box,
// --version and CMake's project(VERSION) all read them from here.

#define XMR_VERSION_MAJOR 1
#define XMR_VERSION_MINOR 1
#define XMR_VERSION_PATCH 0

#define XMR_VERSION_TEXT_(major, minor, patch) #major "." #minor "." #patch
#define XMR_VERSION_TEXT(major, minor, patch) XMR_VERSION_TEXT_(major, minor, patch)
#define XMR_VERSION_STRING XMR_VERSION_TEXT(XMR_VERSION_MAJOR, XMR_VERSION_MINOR, XMR_VERSION_PATCH)
