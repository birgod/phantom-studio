#pragma once

#include <string>

// The page of PhSiteSetup. It POSTs JSON to its own address: {} for how things
// are, {set: {target, property, value, keep}, describe} or {reset: target},
// and is answered {state, error} (PhSiteSetup::describe).
std::string phSitePageHtml();
