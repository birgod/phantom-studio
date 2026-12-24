#include "network/PhOAuth2.hpp"

#include "PhEngine.hpp"
#include "graph/nodes/network/PhHttpRequestNode.hpp"
#include "network/PhHttpClient.hpp"
#include "network/PhHttpRouter.hpp"
#include "network/PhImapClient.hpp"
#include "network/PhIpAddress.hpp"
#include "network/PhNetworkServer.hpp"
#include "network/PhSmtpClient.hpp"
#include "resource/network/PhMailSenderResource.hpp"
#include "resource/network/PhMailboxResource.hpp"
#include "resource/network/PhOAuth2Resource.hpp"
#include "resource/network/PhWebhookSenderResource.hpp"
#include "serialization/PhArchive.hpp"
#include "settings/PhCredentialSettings.hpp"
#include "settings/PhSettingsServer.hpp"
#include "PhEngineConfig.hpp"
#include "PhFakeImapServer.hpp"
#include "PhFakeSmtpServer.hpp"
#include "PhTestCertificates.hpp"

#include <atomic>
#include <deque>
#include <filesystem>
#include <format>
#include <fstream>
#include <functional>
#include <future>
#include <map>
#include <mutex>
#include <thread>

#include <gtest/gtest.h>

using namespace std::chrono_literals;

namespace {

std::map<std::string, std::string> fieldsOf(const std::string &body) {
  std::map<std::string, std::string> out;
  for (auto &[name, value] : phFormDecode(body))
    out[name] = value;
  return out;
}

// A provider's token endpoint on loopback: answers what `answer` says and
// keeps what was asked.
class FakeProvider {
public:
  using Answer = std::function<void(const std::map<std::string, std::string> &,
                                    PhHttpServer::Reply &)>;

  explicit FakeProvider(Answer answer) : _answer(std::move(answer)) {
    std::string why;
    _route = PhHttpRouter::shared().add(
        PhEndpoint(PhIpAddress::loopback(), 0), "/token", {"POST"},
        [this](const PhHttpServer::Request &request,
               PhHttpServer::Reply &reply) {
          const auto fields = fieldsOf(request.body);
          {
            std::lock_guard lock(_mutex);
            _asked.push_back(fields);
          }
          _answer(fields, reply);
        },
        why);
    EXPECT_NE(_route, 0u) << why;
  }
  ~FakeProvider() { PhHttpRouter::shared().remove(_route); }

  PhOAuth2Client client() const {
    PhOAuth2Client client;
    client.tokenUrl = std::format("http://127.0.0.1:{}/token",
                                  PhHttpRouter::shared().port(_route));
    client.authorizeUrl = "https://accounts.example.com/authorize";
    client.clientId = "app";
    client.clientSecret = "app-secret";
    client.scopes = {"mail", "offline"};
    client.timeout = 5s;
    return client;
  }
  std::vector<std::map<std::string, std::string>> asked() {
    std::lock_guard lock(_mutex);
    return _asked;
  }

private:
  Answer _answer;
  PhHttpRouter::Route _route = 0;
  std::mutex _mutex;
  std::vector<std::map<std::string, std::string>> _asked;
};

void json(PhHttpServer::Reply &reply, int status, const std::string &body) {
  reply.set(status, body, "application/json");
}

// What the browser does: follow the authorize URL's redirect_uri with `query`.
int comeBack(const std::string &redirectUri, const std::string &query) {
  const auto [base, path] = phSplitUrl(redirectUri);
  PhHttpClient http(base);
  return http.get(path + "?" + query).status;
}

std::map<std::string, std::string> queryOf(const std::string &url) {
  return fieldsOf(url.substr(url.find('?') + 1));
}

} // namespace

TEST(PhUrl, EncodesAndDecodesAForm) {
  EXPECT_EQ(phUrlEncode("a b&c=d/é~"), "a%20b%26c%3Dd%2F%C3%A9~");
  EXPECT_EQ(phUrlDecode("a+b%20c%2f%zz%4"), "a b c/%zz%4");
  EXPECT_EQ(phFormEncode({{"grant_type", "refresh_token"}, {"x", "1 2"}}),
            "grant_type=refresh_token&x=1%202");
  const PhUrlFields fields = phFormDecode("a=1&&b=x%20y&c&=z");
  ASSERT_EQ(fields.size(), 4u);
  EXPECT_EQ(fields[1], (std::pair<std::string, std::string>{"b", "x y"}));
  EXPECT_EQ(fields[2], (std::pair<std::string, std::string>{"c", ""}));
  EXPECT_EQ(fields[3], (std::pair<std::string, std::string>{"", "z"}));
}

TEST(PhOAuth2, PkceAndXOAuth2AreAsTheStandardsSay) {
  // RFC 7636 appendix B.
  EXPECT_EQ(phOAuth2Challenge("dBjftJeZ4CVP-mB92K27uhbUJU1p1r_wW1gFWFOEjXk"),
            "E9Melhoa2OwvFrEMTJguCHaoeK1t8URWbuGJSstw-cM");
  const std::string verifier = phOAuth2Verifier();
  EXPECT_EQ(verifier.size(), 43u);
  EXPECT_EQ(verifier.find_first_of("+/="), std::string::npos);
  EXPECT_NE(verifier, phOAuth2Verifier());
  // Google's example.
  EXPECT_EQ(phXOAuth2("someuser@example.com",
                      "ya29.vF9dft4qmTc2Nvb3RlckBhdHRhdmlzdGEuY29tCg"),
            "dXNlcj1zb21ldXNlckBleGFtcGxlLmNvbQFhdXRoPUJlYXJlciB5YTI5LnZGOW"
            "RmdDRxbVRjMk52YjNSbGNrQmhkSFJoZG1semRHRXVZMjl0Q2cBAQ==");
}

TEST(PhOAuth2, RefreshesAToken) {
  FakeProvider provider([](const auto &, PhHttpServer::Reply &reply) {
    json(reply, 200,
         R"({"access_token":"at-1","token_type":"Bearer","expires_in":"3600",
             "scope":"mail offline","refresh_token":"rt-2"})");
  });
  const PhOAuth2Result result = phOAuth2Refresh(provider.client(), "rt-1");
  ASSERT_TRUE(result.ok) << result.error;
  EXPECT_EQ(result.token.accessToken, "at-1");
  EXPECT_EQ(result.token.refreshToken, "rt-2");
  EXPECT_EQ(result.token.scope, "mail offline");
  EXPECT_FALSE(result.token.expiresWithin(3000s));
  EXPECT_TRUE(result.token.expiresWithin(3700s));

  const auto asked = provider.asked();
  ASSERT_EQ(asked.size(), 1u);
  EXPECT_EQ(asked[0].at("grant_type"), "refresh_token");
  EXPECT_EQ(asked[0].at("refresh_token"), "rt-1");
  EXPECT_EQ(asked[0].at("client_id"), "app");
  EXPECT_EQ(asked[0].at("client_secret"), "app-secret");
  EXPECT_EQ(asked[0].at("scope"), "mail offline");
}

TEST(PhOAuth2, AnExpiryNotGivenIsNeverNear) {
  FakeProvider provider([](const auto &, PhHttpServer::Reply &reply) {
    json(reply, 200, R"({"access_token":"at"})");
  });
  const PhOAuth2Result result = phOAuth2ClientCredentials(provider.client());
  ASSERT_TRUE(result.ok) << result.error;
  EXPECT_FALSE(result.token.expiresWithin(std::chrono::hours(24 * 365)));
  EXPECT_EQ(provider.asked()[0].at("grant_type"), "client_credentials");
}

TEST(PhOAuth2, ARevokedGrantIsRefusedForGood) {
  FakeProvider provider([](const auto &, PhHttpServer::Reply &reply) {
    json(
        reply, 400,
        R"({"error":"invalid_grant","error_description":"Token has been expired or revoked."})");
  });
  const PhOAuth2Result result = phOAuth2Refresh(provider.client(), "rt");
  EXPECT_FALSE(result.ok);
  EXPECT_TRUE(result.refused);
  EXPECT_FALSE(result.temporary);
  EXPECT_NE(result.error.find("invalid_grant"), std::string::npos);
  EXPECT_NE(result.error.find("revoked"), std::string::npos);
}

TEST(PhOAuth2, ABusyOrAbsentProviderIsAskedAgain) {
  FakeProvider provider(
      [](const auto &, PhHttpServer::Reply &reply) { json(reply, 503, "{}"); });
  PhOAuth2Result result = phOAuth2Refresh(provider.client(), "rt");
  EXPECT_TRUE(result.temporary);
  EXPECT_FALSE(result.refused);

  PhOAuth2Client nobody = provider.client();
  nobody.tokenUrl = "http://127.0.0.1:1/token";
  result = phOAuth2Refresh(nobody, "rt");
  EXPECT_TRUE(result.temporary);
}

TEST(PhOAuth2, SendsNoSecretOverPlainHttpToAnotherMachine) {
  PhOAuth2Client client;
  client.clientId = "app";
  client.tokenUrl = "http://login.example.com/token";
  const PhOAuth2Result result = phOAuth2Refresh(client, "rt");
  EXPECT_TRUE(result.refused);
  EXPECT_NE(result.error.find("https://"), std::string::npos);

  // Unless it is told to: then it is only that nobody answers there.
  client.tokenUrl = "http://0.0.0.0:1/token";
  client.timeout = 2s;
  EXPECT_TRUE(phOAuth2Refresh(client, "rt").refused);
  client.allowsPlainHttp = true;
  EXPECT_TRUE(phOAuth2Refresh(client, "rt").temporary);
}

TEST(PhOAuth2Consent, TheAddressItComesBackToCanBeTheAppsId) {
  FakeProvider provider([](const auto &, PhHttpServer::Reply &reply) {
    json(reply, 200, R"({"access_token":"at"})");
  });
  PhOAuth2Client client = provider.client();
  client.clientId.clear();
  client.isRedirectItsId = true;
  PhOAuth2Consent consent;
  std::string why;
  const auto query = queryOf(consent.start(client, why));
  ASSERT_TRUE(query.contains("client_id")) << why;
  EXPECT_EQ(query.at("client_id"), consent.redirectUri());
  std::thread browser([&] {
    comeBack(query.at("redirect_uri"), "code=c&state=" + query.at("state"));
  });
  const PhOAuth2Result result = consent.wait(5s);
  browser.join();
  ASSERT_TRUE(result.ok) << result.error;
  EXPECT_EQ(provider.asked().at(0).at("client_id"), query.at("client_id"));
}

TEST(PhOAuth2Consent, TakesTheCodeTheBrowserBringsBack) {
  std::string verifier;
  FakeProvider provider([&](const auto &fields, PhHttpServer::Reply &reply) {
    verifier = fields.at("code_verifier");
    json(reply, 200,
         R"({"access_token":"at","refresh_token":"rt","expires_in":3600})");
  });
  PhOAuth2Client client = provider.client();
  client.authorizeFields = {{"access_type", "offline"}};
  PhOAuth2Consent consent;
  std::string why;
  const std::string url = consent.start(client, why);
  ASSERT_FALSE(url.empty()) << why;
  ASSERT_TRUE(url.starts_with("https://accounts.example.com/authorize?"));
  const auto query = queryOf(url);
  EXPECT_EQ(query.at("response_type"), "code");
  EXPECT_EQ(query.at("client_id"), "app");
  EXPECT_EQ(query.at("scope"), "mail offline");
  EXPECT_EQ(query.at("code_challenge_method"), "S256");
  EXPECT_EQ(query.at("access_type"), "offline");
  EXPECT_EQ(query.at("redirect_uri"), consent.redirectUri());
  EXPECT_TRUE(consent.redirectUri().starts_with("http://127.0.0.1:"));

  std::thread browser([&] {
    EXPECT_EQ(comeBack(query.at("redirect_uri"),
                       "code=the-code&state=" + query.at("state")),
              200);
  });
  const PhOAuth2Result result = consent.wait(5s);
  browser.join();
  ASSERT_TRUE(result.ok) << result.error;
  EXPECT_EQ(result.token.refreshToken, "rt");

  const auto asked = provider.asked();
  ASSERT_EQ(asked.size(), 1u);
  EXPECT_EQ(asked[0].at("grant_type"), "authorization_code");
  EXPECT_EQ(asked[0].at("code"), "the-code");
  EXPECT_EQ(asked[0].at("redirect_uri"), query.at("redirect_uri"));
  // The code is no use without the verifier only this process has.
  EXPECT_EQ(phOAuth2Challenge(verifier), query.at("code_challenge"));

  // Listens no more.
  EXPECT_EQ(comeBack(query.at("redirect_uri"), "code=x"), 0);
}

TEST(PhOAuth2Consent, ACallWithAnotherStateIsNotTheSignIn) {
  FakeProvider provider(
      [](const auto &, PhHttpServer::Reply &reply) { json(reply, 500, ""); });
  PhOAuth2Consent consent;
  std::string why;
  const auto query = queryOf(consent.start(provider.client(), why));
  EXPECT_EQ(comeBack(query.at("redirect_uri"), "code=evil&state=guess"), 400);
  const PhOAuth2Result result = consent.wait(200ms);
  EXPECT_FALSE(result.ok);
  EXPECT_NE(result.error.find("did not come back"), std::string::npos);
  EXPECT_TRUE(provider.asked().empty());
}

TEST(PhOAuth2Consent, SaysWhenThePersonDeclines) {
  FakeProvider provider(
      [](const auto &, PhHttpServer::Reply &reply) { json(reply, 500, ""); });
  PhOAuth2Consent consent;
  std::string why;
  const auto query = queryOf(consent.start(provider.client(), why));
  EXPECT_EQ(comeBack(query.at("redirect_uri"),
                     "error=access_denied&state=" + query.at("state")),
            200);
  const PhOAuth2Result result = consent.wait(5s);
  EXPECT_FALSE(result.ok);
  EXPECT_EQ(result.error, "The sign-in was declined in the browser.");
  EXPECT_TRUE(provider.asked().empty());
}

TEST(PhOAuth2Consent, CancelEndsTheWait) {
  FakeProvider provider(
      [](const auto &, PhHttpServer::Reply &reply) { json(reply, 500, ""); });
  PhOAuth2Consent consent;
  std::string why;
  ASSERT_FALSE(consent.start(provider.client(), why).empty()) << why;
  std::thread person([&] {
    std::this_thread::sleep_for(50ms);
    consent.cancel();
  });
  const auto began = std::chrono::steady_clock::now();
  const PhOAuth2Result result = consent.wait(30s);
  person.join();
  EXPECT_LT(std::chrono::steady_clock::now() - began, 5s);
  EXPECT_EQ(result.error, "The sign-in was cancelled.");
}

// ------------------------------------------------------------ The asset

namespace {

template <typename Condition>
bool eventually(Condition condition, std::chrono::milliseconds within = 10s) {
  const auto until = std::chrono::steady_clock::now() + within;
  while (std::chrono::steady_clock::now() < until) {
    if (condition())
      return true;
    std::this_thread::sleep_for(10ms);
  }
  return condition();
}

// Answers in turn from `answers`, the last one again once they run out.
FakeProvider::Answer inTurn(std::vector<std::pair<int, std::string>> answers) {
  auto left = std::make_shared<std::deque<std::pair<int, std::string>>>(
      answers.begin(), answers.end());
  auto mutex = std::make_shared<std::mutex>();
  return [left, mutex](const auto &, PhHttpServer::Reply &reply) {
    std::lock_guard lock(*mutex);
    const auto [status, body] = left->front();
    if (left->size() > 1)
      left->pop_front();
    json(reply, status, body);
  };
}

} // namespace

// An engine of its own (headless): secrets, the settings a sign-in is kept
// in, and the main thread its requests are heard on.
class OAuth2Assets : public ::testing::Test {
protected:
  static void SetUpTestSuite() {
    PhEngineConfig config;
    config.gpu = PhEngineGpu::Off;
    config.display = PhEngineDisplay::Off;
    config.secrets["app"] = "app-secret";
    PhEngine::instance().initialize(config);
  }
  static void TearDownTestSuite() { PhEngine::instance().finalize(); }

  void SetUp() override { secrets().clear(); }

  static std::map<std::string, std::string> &secrets() {
    return PhSettingsServer::section<PhCredentialSettings>()->secrets;
  }
  // What was posted to the main thread happens.
  static void step() { PhEngine::instance().update(); }

  static std::shared_ptr<PhOAuth2Resource> account(const FakeProvider &provider,
                                                   PhOAuth2Grant grant) {
    auto oauth = std::make_shared<PhOAuth2Resource>();
    const PhOAuth2Client client = provider.client();
    oauth->setTokenUrl(client.tokenUrl);
    oauth->setAuthorizeUrl(client.authorizeUrl);
    oauth->setClientId("app");
    oauth->setClientSecret("app");
    oauth->setGrant(grant);
    oauth->setUser("lobby@example.com");
    oauth->setCredential("rt");
    return oauth;
  }
};

TEST_F(OAuth2Assets, KeepsATokenUntilNearItsEnd) {
  FakeProvider provider(inTurn({{200, R"({"access_token":"t1",
                                          "expires_in":3600})"},
                                {200, R"({"access_token":"t2",
                                          "expires_in":30})"}}));
  auto oauth = account(provider, PhOAuth2Grant::ClientCredentials);
  EXPECT_EQ(oauth->accessToken().token.accessToken, "t1");
  EXPECT_EQ(oauth->accessToken().token.accessToken, "t1");
  EXPECT_EQ(provider.asked().size(), 1u);
  EXPECT_EQ(provider.asked()[0].at("client_secret"), "app-secret");
  EXPECT_EQ(oauth->status().severity, PhSeverity::Ok);

  // Test asks now; one that ends within the minute is asked for each time.
  EXPECT_TRUE(PhArchive::fromJson(oauth->test())["ok"].asBool());
  EXPECT_EQ(oauth->accessToken().token.accessToken, "t2");
  EXPECT_EQ(provider.asked().size(), 3u);
}

TEST_F(OAuth2Assets, NotSignedInSaysSoWithoutAsking) {
  FakeProvider provider(inTurn({{500, "{}"}}));
  auto oauth = account(provider, PhOAuth2Grant::AuthorizationCode);
  const PhOAuth2Result result = oauth->accessToken();
  EXPECT_FALSE(result.ok);
  EXPECT_NE(result.error.find("Not signed in"), std::string::npos);
  EXPECT_TRUE(provider.asked().empty());
  EXPECT_EQ(oauth->status().actions, (std::vector<std::string>{"authorize"}));
}

// The regression this catches: a revoked sign-in asked about on every use,
// which a provider throttles.
TEST_F(OAuth2Assets, ARefusalIsKeptUntilASettingChanges) {
  secrets()["rt"] = "rt-1";
  FakeProvider provider(inTurn({{400, R"({"error":"invalid_grant"})"}}));
  auto oauth = account(provider, PhOAuth2Grant::AuthorizationCode);
  EXPECT_TRUE(oauth->accessToken().refused);
  EXPECT_TRUE(oauth->accessToken().refused);
  EXPECT_EQ(provider.asked().size(), 1u);
  EXPECT_EQ(oauth->status().severity, PhSeverity::Error);
  EXPECT_EQ(oauth->status().actions, (std::vector<std::string>{"authorize"}));
  EXPECT_NE(oauth->status().message.find("Authorize"), std::string::npos);

  oauth->setScopes({"mail"});
  EXPECT_TRUE(oauth->accessToken().refused);
  EXPECT_EQ(provider.asked().size(), 2u);
}

TEST_F(OAuth2Assets, ARefreshTokenTheProviderTurnsIsKept) {
  secrets()["rt"] = "rt-1";
  FakeProvider provider(inTurn({{200, R"({"access_token":"a",
                                          "refresh_token":"rt-2",
                                          "expires_in":30})"},
                                {200, R"({"access_token":"b",
                                          "expires_in":30})"}}));
  auto oauth = account(provider, PhOAuth2Grant::AuthorizationCode);
  ASSERT_TRUE(oauth->accessToken().ok);
  // Used before the settings say it, and kept in them after.
  ASSERT_TRUE(oauth->accessToken().ok);
  const auto asked = provider.asked();
  ASSERT_EQ(asked.size(), 2u);
  EXPECT_EQ(asked[0].at("refresh_token"), "rt-1");
  EXPECT_EQ(asked[1].at("refresh_token"), "rt-2");
  step();
  EXPECT_EQ(secrets()["rt"], "rt-2");
}

TEST_F(OAuth2Assets, AuthorizeSignsInThroughTheBrowser) {
  FakeProvider provider(inTurn({{200, R"({"access_token":"from-code",
                                          "refresh_token":"rt-new",
                                          "expires_in":3600})"}}));
  auto oauth = account(provider, PhOAuth2Grant::AuthorizationCode);
  std::string opened;
  auto &network = PhEngine::instance().getSubsystem<PhNetworkServer>();
  const auto heard = network.openUrlRequested().connect(
      [&](const PhOpenUrlRequest &request) { opened = request.url; });

  const auto answer = PhArchive::fromJson(oauth->authorize());
  ASSERT_TRUE(answer["ok"].asBool()) << answer["error"].asString();
  const std::string url = answer["url"].asString();
  step();
  network.openUrlRequested().disconnect(heard);
  EXPECT_EQ(opened, url);
  EXPECT_EQ(oauth->status().actions,
            (std::vector<std::string>{"cancelAuthorization"}));
  const auto query = queryOf(url);
  EXPECT_EQ(query.at("login_hint"), "lobby@example.com");

  EXPECT_EQ(
      comeBack(query.at("redirect_uri"), "code=c&state=" + query.at("state")),
      200);
  ASSERT_TRUE(eventually([&] {
    return oauth->status().severity == PhSeverity::Ok;
  })) << oauth->status().message;
  step();
  EXPECT_EQ(secrets()["rt"], "rt-new");
  // The token the sign-in gave is the first one used.
  EXPECT_EQ(oauth->accessToken().token.accessToken, "from-code");
  EXPECT_EQ(provider.asked().size(), 1u);
}

// ------------------------------------------------------------ Mail

namespace {

struct ServerFiles {
  std::filesystem::path dir =
      std::filesystem::temp_directory_path() /
      ("ph-oauth2-" +
       std::to_string(
           std::chrono::steady_clock::now().time_since_epoch().count()));
  std::string cert, key;
  ServerFiles() {
    std::filesystem::create_directories(dir);
    cert = write("cert.pem", kCertificate);
    key = write("key.pem", kPrivateKey);
  }
  ~ServerFiles() {
    std::error_code ec;
    std::filesystem::remove_all(dir, ec);
  }
  std::string write(const std::string &name, const std::string &text) {
    const auto path = dir / name;
    std::ofstream(path, std::ios::binary) << text;
    return path.string();
  }
};

} // namespace

TEST(PhSmtpClient, AWrongTokenIsAFailedLogin) {
  ServerFiles files;
  PhFakeSmtpServer server;
  server.tlsFromStart = true;
  server.certFile = files.cert;
  server.keyFile = files.key;
  server.mechanisms = {"XOAUTH2"};
  server.start();
  PhSmtpClient::Settings settings;
  settings.host = "127.0.0.1";
  settings.port = server.port();
  settings.security = PhMailSecurity::Tls;
  settings.tls.verify = false;
  settings.user = "lobby@example.com";
  settings.accessToken = "bad-token";
  settings.timeout = 5s;
  PhSmtpClient client;
  PhSmtpClient::Result opened = client.open(settings);
  EXPECT_FALSE(opened.ok);
  EXPECT_TRUE(opened.authFailed);
  EXPECT_EQ(opened.code, 535);
  client.close();
  settings.accessToken = "good-token";
  EXPECT_TRUE(client.open(settings).ok);
  EXPECT_EQ(server.tokensGiven(),
            (std::vector<std::string>{"bad-token", "good-token"}));
}

TEST(PhImapClient, LogsInWithAToken) {
  ServerFiles files;
  for (const bool alongsidePlain : {true, false}) {
    PhFakeImapServer server;
    server.tlsFromStart = true;
    server.certFile = files.cert;
    server.keyFile = files.key;
    server.xoauth2 = true;
    // With PLAIN it has no SASL-IR for XOAUTH2 here: the token follows "+".
    server.plain = alongsidePlain;
    server.start();
    PhImapClient::Settings settings;
    settings.host = "127.0.0.1";
    settings.port = server.port();
    settings.tls.verify = false;
    settings.user = "lobby@example.com";
    settings.accessToken = "bad-token";
    settings.timeout = 5s;
    PhImapClient client;
    PhImapClient::Result opened = client.open(settings);
    EXPECT_FALSE(opened.ok);
    EXPECT_TRUE(opened.authFailed) << opened.error;
    settings.accessToken = "good-token";
    opened = client.open(settings);
    EXPECT_TRUE(opened.ok) << opened.error;
    server.stop();
  }
}

TEST_F(OAuth2Assets, AMailSenderLogsInWithATokenAndAsksAgainWhenRefused) {
  ServerFiles files;
  PhFakeSmtpServer server;
  server.tlsFromStart = true;
  server.certFile = files.cert;
  server.keyFile = files.key;
  server.mechanisms = {"XOAUTH2"};
  server.start();
  // The first has ended early on the server's side.
  FakeProvider provider(inTurn({{200, R"({"access_token":"stale-token",
                                          "expires_in":3600})"},
                                {200, R"({"access_token":"good-token",
                                          "expires_in":3600})"}}));
  auto oauth = account(provider, PhOAuth2Grant::ClientCredentials);
  auto mailer = std::make_shared<PhMailSenderResource>();
  mailer->setHost("127.0.0.1");
  mailer->setPort(server.port());
  mailer->setSecurity(PhMailSecurity::Tls);
  mailer->setVerifyCertificate(false);
  mailer->setOAuth(PhRef<PhOAuth2Resource>(oauth));
  mailer->setFrom("lobby@example.com");
  mailer->setTimeout(5.0);
  mailer->enable();
  PhMailMessage message;
  message.to = {{"", "visitor@example.com"}};
  message.subject = "Hello";
  message.text = "Hi\n";
  auto future = mailer->submit(std::move(message));
  ASSERT_EQ(future.wait_for(20s), std::future_status::ready);
  const PhMailOutcome outcome = future.get();
  EXPECT_TRUE(outcome.ok) << outcome.error;
  // The user came from the OAuth2 asset.
  EXPECT_EQ(server.tokensGiven(),
            (std::vector<std::string>{"stale-token", "good-token"}));
  mailer->disable();
}

TEST_F(OAuth2Assets, AMailSenderNotSignedInSaysWhy) {
  FakeProvider provider(inTurn({{500, "{}"}}));
  auto oauth = account(provider, PhOAuth2Grant::AuthorizationCode);
  auto mailer = std::make_shared<PhMailSenderResource>();
  mailer->setHost("127.0.0.1");
  mailer->setPort(1);
  mailer->setSecurity(PhMailSecurity::Tls);
  mailer->setOAuth(PhRef<PhOAuth2Resource>(oauth));
  mailer->setFrom("lobby@example.com");
  mailer->enable();
  ASSERT_TRUE(eventually([&] {
    return mailer->status().message.find("Not signed in") != std::string::npos;
  })) << mailer->status().message;
  PhMailMessage message;
  message.to = {{"", "visitor@example.com"}};
  auto future = mailer->submit(std::move(message));
  ASSERT_EQ(future.wait_for(10s), std::future_status::ready);
  const PhMailOutcome outcome = future.get();
  EXPECT_FALSE(outcome.ok);
  EXPECT_NE(outcome.error.find("Not signed in"), std::string::npos);
  mailer->disable();
}

TEST_F(OAuth2Assets, AMailboxLogsInWithAToken) {
  ServerFiles files;
  PhFakeImapServer server;
  server.tlsFromStart = true;
  server.certFile = files.cert;
  server.keyFile = files.key;
  server.xoauth2 = true;
  server.plain = false;
  server.deliver("From: a@example.com\r\nTo: lobby@example.com\r\n"
                 "Subject: Waiting\r\n\r\nHello\r\n");
  server.start();
  FakeProvider provider(inTurn({{200, R"({"access_token":"good-token",
                                          "expires_in":3600})"}}));
  auto oauth = account(provider, PhOAuth2Grant::ClientCredentials);
  auto mailbox = std::make_shared<PhMailboxResource>();
  mailbox->setHost("127.0.0.1");
  mailbox->setPort(server.port());
  mailbox->setSecurity(PhMailSecurity::Tls);
  mailbox->setVerifyCertificate(false);
  mailbox->setOAuth(PhRef<PhOAuth2Resource>(oauth));
  mailbox->setTimeout(5.0);
  auto listener = mailbox->listen({});
  mailbox->enable();
  std::vector<std::shared_ptr<const PhReceivedMail>> taken;
  ASSERT_TRUE(eventually([&] {
    for (auto &mail : listener->take())
      taken.push_back(mail);
    return !taken.empty();
  })) << mailbox->status().message;
  EXPECT_EQ(taken.front()->message.subject, "Waiting");
  mailbox->disable();
  server.stop();
}

// ------------------------------------------------------------ Bearer

namespace {

// An API that takes only `good-token`, keeping the Authorization it was given.
class FakeApi {
public:
  FakeApi() {
    std::string why;
    _route = PhHttpRouter::shared().add(
        PhEndpoint(PhIpAddress::loopback(), 0), "/api", {"GET", "POST"},
        [this](const PhHttpServer::Request &request,
               PhHttpServer::Reply &reply) {
          const std::string given = request.header("Authorization");
          {
            std::lock_guard lock(_mutex);
            _given.push_back(given);
          }
          if (given == "Bearer good-token")
            reply.set(200, "ok", "text/plain");
          else
            reply.set(401, "no", "text/plain");
        },
        why);
    EXPECT_NE(_route, 0u) << why;
  }
  ~FakeApi() { PhHttpRouter::shared().remove(_route); }
  std::string url() const {
    return std::format("http://127.0.0.1:{}/api",
                       PhHttpRouter::shared().port(_route));
  }
  std::vector<std::string> given() {
    std::lock_guard lock(_mutex);
    return _given;
  }

private:
  PhHttpRouter::Route _route = 0;
  std::mutex _mutex;
  std::vector<std::string> _given;
};

} // namespace

TEST_F(OAuth2Assets, AnHttpRequestCarriesATokenAndAsksAgainOn401) {
  FakeApi api;
  FakeProvider provider(inTurn({{200, R"({"access_token":"stale-token"})"},
                                {200, R"({"access_token":"good-token"})"}}));
  auto oauth = account(provider, PhOAuth2Grant::ClientCredentials);
  PhHttpRequestNode node;
  node.setUrl(api.url());
  node.setOAuth(PhRef<PhOAuth2Resource>(oauth));
  node.startNode();
  node.findInput("trigger")->receivePulse();
  const auto done = [&] {
    auto outs = node.outputs();
    return outs.size() > 2 && outs[2]->value().isValid();
  };
  for (int i = 0; i < 500 && !done(); ++i) {
    node.process();
    std::this_thread::sleep_for(10ms);
  }
  EXPECT_EQ(node.outputs()[0]->value().toInteger(), 200);
  EXPECT_EQ(api.given(), (std::vector<std::string>{"Bearer stale-token",
                                                   "Bearer good-token"}));
  node.stopNode();
}

TEST_F(OAuth2Assets, AWebhookCarriesATokenAndAsksAgainOn401) {
  FakeApi api;
  FakeProvider provider(inTurn({{200, R"({"access_token":"stale-token"})"},
                                {200, R"({"access_token":"good-token"})"}}));
  auto oauth = account(provider, PhOAuth2Grant::ClientCredentials);
  auto hook = std::make_shared<PhWebhookSenderResource>();
  hook->setUrl(api.url());
  hook->setScheme(PhWebhookScheme::None);
  hook->setOAuth(PhRef<PhOAuth2Resource>(oauth));
  hook->enable();
  auto future = hook->submit(R"({"n":1})");
  ASSERT_EQ(future.wait_for(20s), std::future_status::ready);
  const PhWebhookOutcome outcome = future.get();
  EXPECT_TRUE(outcome.ok) << outcome.error;
  EXPECT_EQ(api.given(), (std::vector<std::string>{"Bearer stale-token",
                                                   "Bearer good-token"}));
  hook->disable();
}
