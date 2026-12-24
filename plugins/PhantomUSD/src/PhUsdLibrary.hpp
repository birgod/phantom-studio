#pragma once

// OpenUSD as a library in the process, apart from what is read with it.

// Keeps this module mapped for the rest of the process: OpenUSD registers
// types and tokens for whoever uses it, some of them code of this module's, and
// has no way to take them back.
void phUsdPinModule();

// Whether OpenUSD found the schemas it ships (UsdGeom's stands for all). They
// are files beside the library, so a bundle can lack them.
bool phUsdHasSchemas();

// Sends what OpenUSD has to say to the engine's log, instead of stderr, until
// asked to stop.
void phUsdStartLogging();
void phUsdStopLogging();
