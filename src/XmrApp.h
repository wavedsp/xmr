/************************************************************************
 *
 *  xmr - Main Application Header
 *
 *  FILE:      XmrApp.h
 *
 *  PURPOSE:   The application class that owns the main window: tabs,
 *             toolbar, contents sidebar, find bar and status line around
 *             the read-only reader. Counterpart of the App class in WinMR
 *             src/main.cpp.
 *
 *             Everything is hidden behind a pimpl so that the GTKMM headers
 *             stay out of the rest of the program.
 *
 *  Update:    2026.11 Created for xmr, port of WinMR
 *
 ************************************************************************/

#pragma once

#include <memory>

namespace xmr {

class XmrApp {
public:
    XmrApp();
    ~XmrApp();

    XmrApp(const XmrApp&) = delete;
    XmrApp& operator=(const XmrApp&) = delete;

    int run(int argc, char** argv);

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

} // namespace xmr
