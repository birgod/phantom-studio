#pragma once

#include "network/PhHttpServer.hpp"
#include "reflection/PhApi.hpp"

#include <string>

// Who may use a page the engine serves to people. HTTP Basic: a browser asks
// for the name and the password itself, and sends them with what the page
// sends too.

// Whether the request gives the password. Any does while there is none, and
// any user name while `user` is empty.
PH_API bool phGivesPassword(const PhHttpServer::Request &request,
                            const std::string &user,
                            const std::string &password);
// What one without it is answered, for a browser to ask for it.
PH_API void phAskForPassword(PhHttpServer::Reply &reply);

// Whether it is not from a page of another site, open in the same browser,
// which would have the user's password sent along: what `Origin` says is where
// it was sent to. `localOnly` also refuses one sent to any name but this
// machine's, as by a site whose name was made to lead here.
PH_API bool phIsOwnRequest(const PhHttpServer::Request &request,
                           bool localOnly);
// Whether `Host` is an address, or a name that only this machine or the local
// network gives one: "localhost", "studio", "studio.local". A site on the
// internet can have its own name lead here, and then passes for this one; what
// asks for no password takes no such name.
PH_API bool phAsksByLocalName(const PhHttpServer::Request &request);
