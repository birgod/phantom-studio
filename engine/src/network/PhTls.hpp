#pragma once

// Mbed TLS's cryptography (PSA) for the engine's own use of it: hashing and
// random numbers. True once it is ready. Safe from any thread, and cheap after
// the first call. cpp-httplib initialises it for itself too.
bool phTlsInitialize();
