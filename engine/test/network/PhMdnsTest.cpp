// Multicast DNS: what is said of a service, and to what questions. The packets
// alone, but for one that goes round this machine's loopback.

#include "network/PhMdns.hpp"

#include "network/PhEndpoint.hpp"
#include "network/PhIpAddress.hpp"
#include "network/PhUdpSocket.hpp"

#include <chrono>
#include <string>
#include <thread>
#include <vector>

#include <gtest/gtest.h>

namespace {

using namespace std::chrono_literals;

const PhIpAddress kHere = *PhIpAddress::fromString("192.168.0.7");

std::string u16(int value) {
  return {static_cast<char>(value >> 8), static_cast<char>(value & 0xff)};
}
std::string name(const std::vector<std::string> &labels) {
  std::string out;
  for (const std::string &label : labels)
    out += static_cast<char>(label.size()) + label;
  return out + '\0';
}
std::string head(int id, int flags, int questions, int answers) {
  return u16(id) + u16(flags) + u16(questions) + u16(answers) + u16(0) + u16(0);
}
std::string question(const std::vector<std::string> &labels, int type,
                     int id = 0) {
  return head(id, 0, 1, 0) + name(labels) + u16(type) + u16(1);
}
int numberAt(const std::string &packet, size_t at) {
  return static_cast<unsigned char>(packet[at]) << 8 |
         static_cast<unsigned char>(packet[at + 1]);
}
int answersIn(const std::string &packet) {
  return packet.size() < 12 ? 0 : numberAt(packet, 6);
}
bool has(const std::string &packet, const std::string &part) {
  return packet.find(part) != std::string::npos;
}

const std::vector<std::string> kType = {"_oscjson", "_tcp", "local"};
const std::vector<std::string> kShow = {"My Show", "_oscjson", "_tcp", "local"};
const std::string kAddress = u16(4) + "\xC0\xA8" + std::string("\0\x07", 2);

PhMdnsResponder responder() {
  return PhMdnsResponder("box", {{"My Show", "_oscjson._tcp", 8109, {"a=1"}},
                                 {"My Show", "_osc._udp", 8109, {}}});
}

} // namespace

TEST(PhMdnsTest, AnswersWhoLooksForItsType) {
  const auto r = responder();
  const std::string answer = r.answer(question(kType, 12), kHere);
  // The name, where it is, its text and the address, of the one type asked for.
  EXPECT_EQ(answersIn(answer), 4);
  EXPECT_EQ(numberAt(answer, 2), 0x8400);
  EXPECT_TRUE(has(answer, name(kType) + u16(12) + u16(1)));
  EXPECT_TRUE(has(answer, name(kShow) + u16(33) + u16(0x8001)));
  EXPECT_TRUE(has(answer, u16(8109) + name({"box", "local"})));
  EXPECT_TRUE(has(answer, std::string("\x03") + "a=1"));
  EXPECT_TRUE(has(answer, kAddress));
  EXPECT_FALSE(has(answer, "_osc" + std::string("\x04") + "_udp"));

  // Whatever the case, and for the list of the types there are.
  EXPECT_EQ(
      answersIn(r.answer(question({"_OSCJSON", "_tcp", "LOCAL"}, 12), kHere)),
      4);
  const std::string types =
      r.answer(question({"_services", "_dns-sd", "_udp", "local"}, 12), kHere);
  EXPECT_EQ(answersIn(types), 2);
  // One record of it alone.
  EXPECT_EQ(answersIn(r.answer(question({"box", "local"}, 1), kHere)), 1);
  EXPECT_EQ(answersIn(r.answer(question(kShow, 16), kHere)), 2);
}

TEST(PhMdnsTest, SaysNothingToWhatIsNoneOfItsBusiness) {
  const auto r = responder();
  EXPECT_EQ(r.answer(question({"_http", "_tcp", "local"}, 12), kHere), "");
  EXPECT_EQ(r.answer(question({"other", "local"}, 1), kHere), "");
  EXPECT_EQ(r.answer(question({"box", "local"}, 28), kHere), "") << "IPv6";
  // To one who knows it already.
  const std::string known = head(0, 0, 1, 1) + name(kType) + u16(12) + u16(1) +
                            name(kType) + u16(12) + u16(1) + u16(0) +
                            u16(4000) + u16(int(name(kShow).size())) +
                            name(kShow);
  EXPECT_EQ(r.answer(known, kHere), "");
  // To what is no question, or no packet: cut short anywhere, or a name that
  // leads back to itself.
  EXPECT_EQ(r.answer(r.announcement(kHere), kHere), "");
  const std::string whole = question(kType, 12);
  for (size_t size = 0; size < whole.size(); ++size)
    EXPECT_EQ(r.answer(whole.substr(0, size), kHere), "") << size;
  EXPECT_EQ(r.answer(head(0, 0, 1, 0) + "\xC0\x0C" + u16(12) + u16(1), kHere),
            "");
}

TEST(PhMdnsTest, OneFromAPortOfItsOwnIsAnsweredAsByANameServer) {
  const auto r = responder();
  const std::string asked = question(kType, 12, 0x1234);
  const std::string answer = r.answer(asked, kHere, true);
  EXPECT_EQ(numberAt(answer, 0), 0x1234);
  EXPECT_EQ(numberAt(answer, 4), 1) << "with its question";
  EXPECT_EQ(answer.substr(12, asked.size() - 12), asked.substr(12));
  EXPECT_FALSE(has(answer, u16(33) + u16(0x8001)));
  EXPECT_TRUE(has(answer, u16(33) + u16(1) + u16(0) + u16(10)))
      << "not to be kept for long";
}

TEST(PhMdnsTest, ANameThatIsTakenIsLeftToWhoHasIt) {
  auto r = responder();
  EXPECT_FALSE(r.yield(r.announcement(kHere))) << "it hears itself";
  EXPECT_FALSE(r.yield(r.probe()));
  PhMdnsResponder other("else", {{"my show", "_oscjson._tcp", 8109, {}}});
  EXPECT_FALSE(r.yield(other.announcement(kHere, true))) << "it is leaving";
  EXPECT_TRUE(r.yield(other.announcement(kHere)));
  EXPECT_EQ(r.services()[0].name, "My Show (2)");
  EXPECT_EQ(r.services()[1].name, "My Show") << "of another type";
  EXPECT_FALSE(r.yield(other.announcement(kHere)));
  PhMdnsResponder second("else", {{"My Show (2)", "_oscjson._tcp", 1, {}}});
  EXPECT_TRUE(r.yield(second.announcement(kHere)));
  EXPECT_EQ(r.services()[0].name, "My Show (3)");

  // As long as a name may be, and none of its characters cut in two.
  std::string wide;
  for (int i = 0; i < 30; ++i)
    wide += "\xE3\x81\x82";
  PhMdnsResponder full("box", {{wide, "_oscjson._tcp", 1, {}}});
  EXPECT_EQ(full.services()[0].name, wide.substr(0, 63));
  PhMdnsResponder same("else", {{wide, "_oscjson._tcp", 1, {}}});
  EXPECT_TRUE(full.yield(same.announcement(kHere)));
  EXPECT_EQ(full.services()[0].name, wide.substr(0, 57) + " (2)");
}

TEST(PhMdnsTest, LeavingIsSaidWithNoTimeLeft) {
  const auto r = responder();
  const std::string there = r.announcement(kHere);
  EXPECT_EQ(answersIn(there), 7);
  EXPECT_TRUE(
      has(there, name(kShow) + u16(33) + u16(0x8001) + u16(0) + u16(120)));
  EXPECT_TRUE(has(r.announcement(kHere, true),
                  name(kShow) + u16(33) + u16(0x8001) + u16(0) + u16(0)));
}

TEST(PhMdnsTest, IsFoundOnThisMachine) {
  // On the loopback only: a test is nobody else's business.
  const PhIpAddress loopback = PhIpAddress::loopback();
  PhUdpSocket client;
  ASSERT_TRUE(client.bind(PhEndpoint(loopback, 0)));
  ASSERT_TRUE(client.setMulticastInterface(loopback));
  const std::string type =
      "_phtest" + std::to_string(client.localEndpoint().port());
  PhMdnsAdvertiser advertiser({{"Here", type + "._udp", 4321, {}}}, loopback);
  for (int i = 0; i < 1000 && !advertiser.isAnnounced(); ++i)
    std::this_thread::sleep_for(5ms);
  if (!advertiser.isAnnounced())
    GTEST_SKIP() << "no multicast on the loopback here";
  EXPECT_EQ(advertiser.names(), std::vector<std::string>{"Here"});

  const std::string asked = question({type, "_udp", "local"}, 12, 7);
  std::string answer;
  for (int i = 0; i < 20 && answer.empty(); ++i) {
    client.sendTo(asked.data(), asked.size(),
                  PhEndpoint(*PhIpAddress::fromString("224.0.0.251"), 5353));
    char buffer[2000];
    PhEndpoint from;
    if (client.waitReadable(200ms))
      if (const long size = client.receiveFrom(buffer, sizeof(buffer), from);
          size > 0)
        answer.assign(buffer, static_cast<size_t>(size));
  }
  if (answer.empty())
    GTEST_SKIP() << "no multicast on the loopback here";
  EXPECT_EQ(numberAt(answer, 0), 7);
  EXPECT_TRUE(has(answer, name({"Here", type, "_udp", "local"})));
  EXPECT_TRUE(has(answer, u16(4321)));
}

// ── Finding ────────────────────────────────────────────────────────────────

namespace {

std::string record(const std::vector<std::string> &labels, int type,
                   const std::string &data, int seconds = 120) {
  return name(labels) + u16(type) + u16(1) + u16(0) + u16(seconds) +
         u16(int(data.size())) + data;
}
std::string srv(int port, const std::vector<std::string> &host) {
  return u16(0) + u16(0) + u16(port) + name(host);
}

} // namespace

TEST(PhMdnsTest, FindsWhatAnswers) {
  const auto r = responder();
  PhMdnsFinder finder("_oscjson._tcp");
  const std::string answer = r.answer(finder.question(7), kHere, true);
  EXPECT_EQ(numberAt(answer, 0), 7);
  finder.take(answer, *PhIpAddress::fromString("192.168.0.9"));
  const auto found = finder.found();
  ASSERT_EQ(found.size(), 1u) << "the one of the type";
  EXPECT_EQ(found[0],
            (PhMdnsFound{"My Show", "box.local", kHere, 8109, {"a=1"}}));
  EXPECT_EQ(found[0].value("A"), "1");
  EXPECT_EQ(found[0].value("b"), "");
  finder.take(answer, kHere);
  EXPECT_EQ(finder.found(), found) << "said again, it is still one";
  finder.take(r.announcement(kHere, true), kHere);
  EXPECT_TRUE(finder.found().empty()) << "it left";
}

TEST(PhMdnsTest, AsksOnAboutWhoSaidOnlyItsName) {
  PhMdnsFinder finder("_oscjson._tcp");
  finder.take(head(0, 0x8400, 0, 1) + record(kType, 12, name(kShow)), kHere);
  EXPECT_TRUE(finder.found().empty()) << "nobody knows where";
  const std::string more = finder.question();
  EXPECT_EQ(numberAt(more, 4), 2);
  finder.take(responder().answer(more, kHere), kHere);
  ASSERT_EQ(finder.found().size(), 1u);
  EXPECT_EQ(numberAt(finder.question(), 4), 1);

  // Without an address it is where the answer came from.
  PhMdnsFinder other("_oscjson._tcp");
  other.take(head(0, 0x8400, 0, 1) +
                 record(kShow, 33, srv(80, {"far", "local"})),
             kHere);
  ASSERT_EQ(other.found().size(), 1u);
  EXPECT_EQ(other.found()[0].address, kHere);
  EXPECT_EQ(other.found()[0].host, "far.local");
}

TEST(PhMdnsTest, WhatIsNoAnswerIsNotTaken) {
  const auto r = responder();
  const std::string whole = r.announcement(kHere);
  PhMdnsFinder finder("_oscjson._tcp");
  for (size_t size = 0; size < whole.size(); ++size)
    finder.take(whole.substr(0, size), kHere);
  finder.take(r.probe(), kHere); // a question
  // Of another type, one of no name, and texts that say they are longer.
  finder.take(head(0, 0x8400, 0, 2) +
                  record({"X", "_http", "_tcp", "local"}, 33,
                         srv(80, {"box", "local"})) +
                  record(kType, 33, srv(80, {"box", "local"})),
              kHere);
  EXPECT_TRUE(finder.found().empty());
  finder.take(head(0, 0x8400, 0, 2) +
                  record(kShow, 33, srv(80, {"box", "local"})) +
                  record(kShow, 16, std::string("\0\x03", 2) + "a=1\xFFz"),
              kHere);
  ASSERT_EQ(finder.found().size(), 1u);
  EXPECT_EQ(finder.found()[0].text, (std::vector<std::string>{"a=1", "z"}));

  // One who makes them up without end.
  for (int i = 0; i < 1000; ++i)
    finder.take(head(0, 0x8400, 0, 1) +
                    record({std::to_string(i), "_oscjson", "_tcp", "local"}, 33,
                           srv(80, {"box", "local"})),
                kHere);
  EXPECT_LE(finder.found().size(), 256u);
}

TEST(PhMdnsTest, OneOnThisMachineIsFound) {
  const PhIpAddress loopback = PhIpAddress::loopback();
  const std::string type = "_phfind._udp";
  PhMdnsAdvertiser advertiser({{"Here", type, 4321, {"k=v"}}}, loopback);
  for (int i = 0; i < 1000 && !advertiser.isAnnounced(); ++i)
    std::this_thread::sleep_for(5ms);
  if (!advertiser.isAnnounced())
    GTEST_SKIP() << "no multicast on the loopback here";
  std::this_thread::sleep_for(50ms);
  const auto found = phMdnsFind(type, 1s, {}, loopback);
  if (found.empty())
    GTEST_SKIP() << "no multicast on the loopback here";
  // Perhaps one of another run beside this one, too.
  EXPECT_EQ(found[0].port, 4321);
  EXPECT_EQ(found[0].address, loopback);
  EXPECT_EQ(found[0].value("k"), "v");

  std::stop_source stop;
  stop.request_stop();
  EXPECT_TRUE(phMdnsFind(type, 60s, stop.get_token(), loopback).empty())
      << "and at once";
}
