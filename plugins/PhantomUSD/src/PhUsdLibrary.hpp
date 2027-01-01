#pragma once

// OpenUSD as a library in the process, apart from what is read with it.

// Keeps this module mapped for the rest of the process: OpenUSD registers
// types and tokens for whoever uses it, some of them code of this module's, and
// has no way to take them back.
void phUsdPinModule();

// Has OpenUSD read its files instead of mapping them on Windows, where one that
// is mapped cannot be written over: a stage stays open while something in it
// moves. What is in a package is all kept in memory meanwhile. Does nothing
// elsewhere: a file that is read stays open, and a stage with one for each
// frame soon has as many as a process may. Whoever started the process may have
// said otherwise.
void phUsdKeepFilesFree();

// Whether OpenUSD found the schemas it ships (UsdGeom's stands for all). They
// are files beside the library, so a bundle can lack them.
bool phUsdHasSchemas();

// Sends what OpenUSD has to say to the engine's log, instead of stderr, until
// asked to stop.
void phUsdStartLogging();
void phUsdStopLogging();
