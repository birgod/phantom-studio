// The formulas people type: what they give, what goes together, and what is
// said about one that cannot be read.

#include <core/PhColor.hpp>
#include <math/PhExpression.hpp>
#include <math/PhVector.hpp>

#include <cmath>
#include <limits>
#include <memory>
#include <numbers>
#include <string>
#include <vector>

#include <gtest/gtest.h>

namespace {

using Value = PhExpressionValue;

Value vec(std::initializer_list<double> numbers) {
  Value value;
  value.width = static_cast<int>(numbers.size());
  std::ranges::copy(numbers, value.v.begin());
  return value;
}

Value valueOf(const std::string &text, const std::vector<Value> &given = {}) {
  const PhExpression expression(text);
  std::string error;
  const auto value = expression.evaluate(given, &error);
  EXPECT_TRUE(value) << text << ": " << error;
  return value.value_or(Value(std::numeric_limits<double>::quiet_NaN()));
}

double numberOf(const std::string &text, const std::vector<Value> &given = {}) {
  const Value value = valueOf(text, given);
  EXPECT_EQ(value.width, 1) << text;
  return value.v[0];
}

std::string readError(const std::string &text) {
  return PhExpression(text).error();
}

// What is wrong with it once it has its values.
std::string runError(const std::string &text,
                     const std::vector<Value> &given = {}) {
  const PhExpression expression(text);
  EXPECT_EQ(expression.error(), "") << text;
  std::string error;
  EXPECT_FALSE(expression.evaluate(given, &error)) << text;
  return error;
}

} // namespace

TEST(PhExpressionTest, BindsAsArithmeticDoes) {
  EXPECT_DOUBLE_EQ(numberOf("1 + 2 * 3"), 7.0);
  EXPECT_DOUBLE_EQ(numberOf("(1 + 2) * 3"), 9.0);
  EXPECT_DOUBLE_EQ(numberOf("10 - 4 - 3"), 3.0);
  EXPECT_DOUBLE_EQ(numberOf("24 / 4 / 2"), 3.0);
  EXPECT_DOUBLE_EQ(numberOf("-3 ** 2"), -9.0);
  EXPECT_DOUBLE_EQ(numberOf("2 ** 3 ** 2"), 512.0);
  EXPECT_DOUBLE_EQ(numberOf("2 ** -1"), 0.5);
  EXPECT_DOUBLE_EQ(numberOf("2 - -3"), 5.0);
  EXPECT_DOUBLE_EQ(numberOf(".5 + 1.5e2 + 2."), 152.5);
  EXPECT_DOUBLE_EQ(numberOf("\n 1\n+ 1 \t"), 2.0);
}

TEST(PhExpressionTest, ComparesAndChooses) {
  EXPECT_TRUE(valueOf("1 < 2").truth);
  EXPECT_FALSE(valueOf("(1 < 2) + 0").truth) << "a sum is a number";
  EXPECT_DOUBLE_EQ(numberOf("1 < 2 && 2 < 1 || 3 >= 3"), 1.0);
  EXPECT_DOUBLE_EQ(numberOf("1 < 2 and not 2 < 1"), 1.0);
  EXPECT_DOUBLE_EQ(numberOf("!0 + 1"), 2.0);
  EXPECT_DOUBLE_EQ(numberOf("x > 0.5 ? 10 : 20", {0.7}), 10.0);
  EXPECT_DOUBLE_EQ(numberOf("x > 0.5 ? 10 : x > 0.2 ? 20 : 30", {0.1}), 30.0);
  EXPECT_DOUBLE_EQ(numberOf("true ? 1 : 2"), 1.0);
  // The part not chosen may have no answer.
  EXPECT_DOUBLE_EQ(numberOf("x >= 0 ? sqrt(x) : 0", {-4.0}), 0.0);
}

TEST(PhExpressionTest, DividingByZeroIsZeroAndTheRestWrapsUpwards) {
  EXPECT_DOUBLE_EQ(numberOf("1 / 0"), 0.0);
  EXPECT_DOUBLE_EQ(numberOf("1 % 0"), 0.0);
  EXPECT_DOUBLE_EQ(numberOf("7 % 3"), 1.0);
  EXPECT_DOUBLE_EQ(numberOf("-1 % 3"), 2.0);
  EXPECT_DOUBLE_EQ(numberOf("-3 % 3"), 0.0);
  EXPECT_DOUBLE_EQ(numberOf("1 % -3"), -2.0);
}

TEST(PhExpressionTest, KnowsItsFunctions) {
  EXPECT_NEAR(numberOf("sin(pi / 2) + cos(tau)"), 2.0, 1e-12);
  EXPECT_NEAR(numberOf("degrees(atan2(1, 1))"), 45.0, 1e-12);
  EXPECT_NEAR(numberOf("sin(radians(30))"), 0.5, 1e-12);
  EXPECT_DOUBLE_EQ(numberOf("min(3, 1, 2) + max(1, 5, 2, 4)"), 6.0);
  EXPECT_DOUBLE_EQ(numberOf("clamp(5, 0, 2) + saturate(-1)"), 2.0);
  EXPECT_DOUBLE_EQ(numberOf("lerp(10, 20, 0.25) + mix(0, 4, 0.5)"), 14.5);
  EXPECT_DOUBLE_EQ(numberOf("map(0.5, 0, 1, 100, 200)"), 150.0);
  EXPECT_DOUBLE_EQ(numberOf("map(0.5, 1, 1, 100, 200)"), 100.0)
      << "as the Map node: no range is its start";
  EXPECT_DOUBLE_EQ(numberOf("step(1, 1) + step(1, 0.9)"), 1.0);
  EXPECT_DOUBLE_EQ(numberOf("smoothstep(0, 2, 1) + smoothstep(1, 1, 3)"), 1.5);
  EXPECT_DOUBLE_EQ(numberOf("fract(-0.25) + sign(-3) + round(2.5)"), 2.75);
  EXPECT_DOUBLE_EQ(numberOf("log2(8) + log10(100) + pow(2, 3)"), 13.0);
}

TEST(PhExpressionTest, OneOrTheOtherAndNotBoth) {
  EXPECT_DOUBLE_EQ(numberOf("xor(1, 0) + xor(0, 1)"), 2.0);
  EXPECT_DOUBLE_EQ(numberOf("xor(0, 0) + xor(2, 5)"), 0.0)
      << "whatever number it is, what is not 0 is true";
  EXPECT_DOUBLE_EQ(numberOf("xor(1 < 2, 3 < 2)"), 1.0);
  EXPECT_DOUBLE_EQ(numberOf("xor(1, 1, 1)"), 1.0) << "an odd number of them";
}

TEST(PhExpressionTest, WorksOnTheBitsOfWholeNumbers) {
  EXPECT_DOUBLE_EQ(numberOf("bitand(12, 10)"), 8.0);
  EXPECT_DOUBLE_EQ(numberOf("bitor(12, 10)"), 14.0);
  EXPECT_DOUBLE_EQ(numberOf("bitxor(12, 10)"), 6.0);
  EXPECT_DOUBLE_EQ(numberOf("bitor(1, 2, 4, 8)"), 15.0);
  EXPECT_DOUBLE_EQ(numberOf("bitnot(0) + bitnot(5)"), -7.0);
  EXPECT_DOUBLE_EQ(numberOf("bitshift(3, 4)"), 48.0);
  EXPECT_DOUBLE_EQ(numberOf("bitshift(48, -4)"), 3.0);
  EXPECT_DOUBLE_EQ(numberOf("bitand(bitshift(x, -3), 1)", {13.0}), 1.0)
      << "one step of a pattern";

  EXPECT_DOUBLE_EQ(numberOf("bitand(7.9, 15.9)"), 7.0);
  EXPECT_DOUBLE_EQ(numberOf("bitor(-2.9, 0)"), -2.0);
  EXPECT_DOUBLE_EQ(numberOf("bitand(-1, 255)"), 255.0);
  EXPECT_DOUBLE_EQ(numberOf("bitshift(-5, -1)"), -3.0);
  EXPECT_DOUBLE_EQ(numberOf("bitshift(-5, -99)"), -1.0);

  // More than 32 bits, and what no whole number holds.
  EXPECT_DOUBLE_EQ(numberOf("bitshift(1, 40)"), 1099511627776.0);
  EXPECT_DOUBLE_EQ(numberOf("bitshift(1, 1e9)"), 9007199254740991.0);
  EXPECT_DOUBLE_EQ(numberOf("bitor(-1e300, 0)"), -9007199254740992.0);
  EXPECT_DOUBLE_EQ(numberOf("bitor(sqrt(-1), 3)"), 3.0);
  EXPECT_DOUBLE_EQ(numberOf("bitshift(5, sqrt(-1))"), 5.0);

  EXPECT_EQ(valueOf("bitand(vec3(1, 2, 3), 2)").v, vec({0, 2, 2}).v);
}

// The same on every machine and every run: a show looks as it did.
TEST(PhExpressionTest, NoiseAndRandomFollowFromWhatTheyAreGiven) {
  double least = 1.0;
  double most = -1.0;
  double sum = 0.0;
  for (int i = 0; i < 2000; ++i) {
    const double random = numberOf("random(x)", {static_cast<double>(i)});
    EXPECT_GE(random, 0.0);
    EXPECT_LT(random, 1.0);
    sum += random;
    const double x = i * 0.05;
    const double noise = numberOf("noise(x)", {x});
    least = std::min(least, noise);
    most = std::max(most, noise);
    EXPECT_LT(std::abs(noise - numberOf("noise(x)", {x + 0.001})), 0.01)
        << "it does not jump";
  }
  EXPECT_NEAR(sum / 2000.0, 0.5, 0.03);
  EXPECT_GE(least, -1.0);
  EXPECT_LE(most, 1.0);
  EXPECT_LT(least, -0.7);
  EXPECT_GT(most, 0.7);
  EXPECT_DOUBLE_EQ(numberOf("random(0)"), numberOf("random(-0.0)"));
  EXPECT_NEAR(numberOf("random(1)"), 0.5345422839126993, 1e-15);
}

TEST(PhExpressionTest, WorksOnVectorsAndTheirParts) {
  EXPECT_EQ(valueOf("vec3(1, 2, 3) * 2").v, vec({2, 4, 6}).v);
  EXPECT_EQ(valueOf("10 - a", {vec({1, 2})}).v, vec({9, 8}).v);
  EXPECT_EQ(valueOf("vec4(a, 0.5, 1)", {vec({1, 2})}).v, vec({1, 2, 0.5, 1}).v);
  EXPECT_EQ(valueOf("vec3(7)").v, vec({7, 7, 7}).v);
  EXPECT_EQ(valueOf("a.zyx", {vec({1, 2, 3})}).v, vec({3, 2, 1}).v);
  EXPECT_DOUBLE_EQ(numberOf("a.r + a.b", {vec({1, 2, 3})}), 4.0);
  EXPECT_EQ(valueOf("a.xx", {vec({1, 2})}).width, 2);
  EXPECT_DOUBLE_EQ(numberOf("length(vec2(3, 4)) + dot(a, a)", {vec({1, 2})}),
                   10.0);
  EXPECT_DOUBLE_EQ(numberOf("distance(vec2(1, 1), vec2(4, 5))"), 5.0);
  EXPECT_EQ(valueOf("cross(vec3(1, 0, 0), vec3(0, 1, 0))").v, vec({0, 0, 1}).v);
  EXPECT_EQ(valueOf("normalize(vec2(0, 5))").v, vec({0, 1}).v);
  EXPECT_EQ(valueOf("normalize(vec2(0))").v, vec({0, 0}).v);
  EXPECT_EQ(valueOf("clamp(a, 0, 1)", {vec({-1, 0.5, 3})}).v,
            vec({0, 0.5, 1}).v);
}

TEST(PhExpressionTest, AsksForItsNamesOnceInOrder) {
  const PhExpression expression("b * a + sin(time) + b.x + pi + つまみ");
  EXPECT_EQ(expression.error(), "");
  EXPECT_EQ(expression.names(),
            (std::vector<std::string>{"b", "a", "time", "つまみ"}));
  EXPECT_DOUBLE_EQ(numberOf("つまみ * 2", {4.0}), 8.0);
}

TEST(PhExpressionTest, SaysWhatIsWrongWithWhatIsTyped) {
  const auto says = [](const std::string &text, const std::string &part) {
    EXPECT_NE(readError(text).find(part), std::string::npos)
        << text << ": " << readError(text);
  };
  says("", "nothing here yet");
  says("  ", "nothing here yet");
  says("1 +", "end is missing");
  says("1 2", "operator is missing before 2");
  says("(1 + 2", "not closed");
  says("sin(1", "sin( is not closed");
  says("1 + 2)", "no ( before it");
  says("* 2", "value is missing before *");
  says("sine(1)", "no function sine");
  says("sin", "write sin(x)");
  says("clamp(1, 2)", "clamp takes clamp(x, min, max), and here it is given 2");
  says("sin()", "given 0");
  says("a ^ 2", "x ** 2");
  says("a = 2", "Write ==");
  says("a & b", "Write &&");
  says("a & b", "bitand(a, b)");
  says("a | b", "bitor(a, b)");
  says("a ^ 2", "bitxor(a, b)");
  says("~a", "bitnot(x)");
  says("a << 2", "bitshift(x, places)");
  says("a >> 2", "bitshift(x, places)");
  says("1 < 2 < 3", "two at a time");
  says("a ? 1", "needs a :");
  says("a.q", ".q is no part");
  says("a.", "After a .");
  says("1, 2", "vec2(a, b)");
  says("a # b", "\"#\" means nothing");
  says("1e999", "not a number it can hold");
  // What an input method leaves behind looks like the plain sign.
  says("sin（1）", "\"（\" is a full-width character");
  says("a　+ b", "full-width");
  says("a ＋ b", "\"＋\" is a full-width character");
}

TEST(PhExpressionTest, SaysWhatDoesNotGoTogether) {
  EXPECT_NE(runError("a + b", {vec({1, 2}), vec({1, 2, 3})})
                .find("a vector of 2 and a vector of 3"),
            std::string::npos);
  EXPECT_NE(runError("a < 1", {vec({1, 2})}).find("< takes single numbers"),
            std::string::npos);
  EXPECT_NE(runError("a.z", {vec({1, 2})}).find(".z is asked of a vector of 2"),
            std::string::npos);
  EXPECT_NE(runError("vec3(1, 2)").find("made of 3 numbers, and is given 2"),
            std::string::npos);
  EXPECT_NE(runError("sqrt(-1)").find("not a number"), std::string::npos);
  EXPECT_NE(runError("10 ** 400").find("not a number"), std::string::npos);
  EXPECT_NE(runError("a").find("no value for a"), std::string::npos);
}

// However it is written, it is read or refused; it brings nothing down.
TEST(PhExpressionTest, HoldsOutAgainstVeryLongAndVeryDeepOnes) {
  std::string sum = "1";
  for (int i = 0; i < 100000; ++i)
    sum += "+1";
  EXPECT_DOUBLE_EQ(numberOf(sum), 100001.0);

  const auto nested = [](int depth) {
    return std::string(depth, '(') + "1" + std::string(depth, ')');
  };
  EXPECT_DOUBLE_EQ(numberOf(nested(80)), 1.0);
  EXPECT_NE(readError(nested(100000)).find("too many brackets"),
            std::string::npos);
  EXPECT_NE(readError(std::string(100000, '-') + "1").find("too many"),
            std::string::npos);
  std::string powers = "1";
  for (int i = 0; i < 100000; ++i)
    powers += "**1";
  EXPECT_NE(readError(powers).find("too many"), std::string::npos);

  // Every short run of its signs.
  const std::string signs = "1a.,()+-*/%<>=!?:&|^ \xe3\x80";
  for (const char a : signs)
    for (const char b : signs)
      for (const char c : signs) {
        const PhExpression expression(std::string{a, b, c});
        const std::vector<Value> given(expression.names().size(), 1.0);
        std::string error;
        EXPECT_TRUE(expression.evaluate(given, &error) || !error.empty());
      }
}

TEST(PhExpressionTest, TakesWhatAWireCarries) {
  EXPECT_DOUBLE_EQ(Value::from(PhVariant())->v[0], 0.0);
  EXPECT_DOUBLE_EQ(Value::from(PhVariant(3))->v[0], 3.0);
  EXPECT_TRUE(Value::from(PhVariant(true))->truth);
  EXPECT_DOUBLE_EQ(Value::from(PhVariant(" -1.5 "))->v[0], -1.5);
  EXPECT_FALSE(Value::from(PhVariant("3 apples")));
  EXPECT_FALSE(Value::from(PhVariant("1 + 1"))) << "text is no formula";
  EXPECT_FALSE(Value::from(PhVariant("")));
  EXPECT_EQ(
      Value::from(PhVariant(std::make_shared<PhVector3f>(1.f, 2.f, 3.f)))->v,
      vec({1, 2, 3}).v);
  const auto color =
      Value::from(PhVariant(std::make_shared<PhColor>(0.5f, 0.f, 1.f, 0.25f)));
  EXPECT_EQ(color->width, 4);
  EXPECT_EQ(color->v, vec({0.5, 0, 1, 0.25}).v);
  using List = std::vector<PhVariant>;
  EXPECT_EQ(Value::from(PhVariant(std::make_shared<List>(List{1, 2.5})))->v,
            vec({1, 2.5}).v);
  EXPECT_FALSE(
      Value::from(PhVariant(std::make_shared<List>(List{1, 2, 3, 4, 5}))));
  EXPECT_FALSE(Value::from(PhVariant(std::make_shared<List>(List{"a"}))));

  EXPECT_TRUE(valueOf("1 < 2").toVariant().isBool());
  EXPECT_TRUE(valueOf("1 + 2").toVariant().isDouble());
  const auto vector = valueOf("vec2(1, 2)").toVariant().getAs<PhVector2f>();
  ASSERT_TRUE(vector);
  EXPECT_FLOAT_EQ(vector->y(), 2.0f);
}

// Which object a name is, is for whoever evaluates it; here only what is said.
TEST(PhExpressionTest, ReadsPropertiesOfObjects) {
  const std::string text = "@Slider.value * 2 + @\"Front Light\"."
                           "color.r / @[a-1]#LightComponent3d.gain";
  // An id says all there is to say.
  EXPECT_NE(readError(text), "");

  const PhExpression expression(
      "@Slider.value * 2 + @\"Front Light\".color.rb.y "
      "- @Left/Lamp#LightComponent3d.gain + @[a-1].x + time");
  ASSERT_EQ(expression.error(), "");
  const auto &references = expression.references();
  ASSERT_EQ(references.size(), 4u);
  EXPECT_EQ(references[0].object, "Slider");
  EXPECT_EQ(references[0].property, "value");
  EXPECT_EQ(references[0].at, 0u);
  EXPECT_EQ(references[0].length, 7u);
  EXPECT_EQ(references[0].parts, 0b1111u);
  EXPECT_EQ(references[1].object, "Front Light");
  EXPECT_EQ(references[1].property, "color");
  EXPECT_EQ(references[1].parts, 0b0101u) << "red and blue";
  EXPECT_EQ(references[2].object, "Left/Lamp");
  EXPECT_EQ(references[2].component, "LightComponent3d");
  EXPECT_TRUE(references[3].byId);
  EXPECT_EQ(references[3].object, "a-1");
  EXPECT_EQ(expression.names(), std::vector<std::string>{"time"});

  Value color;
  color.width = 4;
  color.v = {0.1, 0.2, 0.3, 1.0};
  // The names first, then the properties.
  const std::vector<Value> given{100.0, 5.0, color, 1.0, 1000.0};
  const auto value = expression.evaluate(given);
  ASSERT_TRUE(value);
  EXPECT_DOUBLE_EQ(value->v[0], 10.0 + 0.3 - 1.0 + 1000.0 + 100.0);
}

TEST(PhExpressionTest, SaysHowAPropertyIsWritten) {
  EXPECT_NE(readError("@").find("name of an object"), std::string::npos);
  EXPECT_NE(readError("@Slider").find("@Slider.value"), std::string::npos);
  EXPECT_NE(readError("@Slider * 2").find("@Slider.value"), std::string::npos);
  EXPECT_NE(readError("@\"Slider.value").find("not closed"), std::string::npos);
  EXPECT_NE(readError("@[].value"), "");
  EXPECT_NE(readError("@Lamp#.value").find("type of a component"),
            std::string::npos);
  // Divided by a number, not in a group.
  EXPECT_DOUBLE_EQ(numberOf("@a.x/2", {6.0}), 3.0);
}

// The way a sound is worked out says the same as the way everything else is.
TEST(PhExpressionTest, NumbersAloneGiveTheSameAsValues) {
  for (const char *text :
       {"a + b * 2 - a / b", "a % b", "a ** b", "-a", "min(a, b)", "tanh(a)",
        "clamp(a, 0, b)", "a < b ? a : b", "a > b && b > 0 ? 1 : 2",
        "sin(a) * cos(b)", "abs(a) + floor(b) + sqrt(abs(b))", "a == b",
        "!(a >= b) || a != b"}) {
    const PhExpression expression(text);
    std::string error;
    const auto room = expression.numbersNeeded(&error);
    ASSERT_TRUE(room) << text << ": " << error;
    std::vector<double> scratch(*room);
    for (const double a : {-1.5, 0.0, 0.25, 3.0})
      for (const double b : {0.5, 2.0, 3.0}) {
        std::vector<double> given;
        std::vector<Value> values;
        for (const std::string &name : expression.names()) {
          given.push_back(name == "a" ? a : b);
          values.emplace_back(given.back());
        }
        const auto slow = expression.evaluate(values);
        const double fast =
            expression.evaluateNumbers(given.data(), scratch.data());
        if (slow)
          EXPECT_DOUBLE_EQ(fast, slow->v[0])
              << text << " of " << a << ", " << b;
        else
          EXPECT_FALSE(std::isfinite(fast)) << text << " of " << a << ", " << b;
      }
  }
}

TEST(PhExpressionTest, WhatHasVectorsInItIsNotNumbersAlone) {
  std::string error;
  EXPECT_FALSE(PhExpression("vec2(a, 1)").numbersNeeded(&error));
  EXPECT_FALSE(error.empty());
  error.clear();
  EXPECT_FALSE(PhExpression("a * @Slider.value").numbersNeeded(&error));
  EXPECT_NE(error.find("@"), std::string::npos);
}

// --- Functions of whoever evaluates it --------------------------------------

namespace {

// Notes every call, and gives the sum of what it was given.
class Notes : public PhExpressionCaller {
public:
  std::vector<std::vector<double>> calls;
  double call(size_t function, const double *given, int count) override {
    std::vector<double> made{static_cast<double>(function)};
    made.insert(made.end(), given, given + count);
    calls.push_back(made);
    double sum = 0.0;
    for (int i = 0; i < count; ++i)
      sum += given[i];
    return sum;
  }
};

const std::vector<PhExpressionFunction> kOwn = {{"get", "row", 1, 1},
                                                {"put", "row, value", 2, 2}};

double worked(const char *text, std::vector<double> given, Notes &notes) {
  const PhExpression expression(text, kOwn);
  std::string error;
  const auto room = expression.numbersNeeded(&error);
  EXPECT_TRUE(room) << text << ": " << error;
  if (!room)
    return 0.0;
  // One too many, to see that no more is taken than was said.
  std::vector<double> scratch(*room + 1, 77.0);
  notes.calls.clear();
  const double value =
      expression.evaluateNumbers(given.data(), scratch.data(), &notes);
  EXPECT_EQ(scratch.back(), 77.0) << text;
  return value;
}

} // namespace

TEST(PhExpressionTest, CallsWhatItWasGiven) {
  Notes notes;
  EXPECT_DOUBLE_EQ(worked("get(a) * 2 + put(a + 1, 5)", {3.0}, notes), 15.0);
  EXPECT_EQ(notes.calls, (std::vector<std::vector<double>>{{0, 3}, {1, 4, 5}}));
  EXPECT_DOUBLE_EQ(worked("put(1, 2); put(3, 4); get(9);", {}, notes), 9.0);
  EXPECT_EQ(notes.calls,
            (std::vector<std::vector<double>>{{1, 1, 2}, {1, 3, 4}, {0, 9}}));

  const PhExpression expression("put(a, 1)", kOwn);
  EXPECT_TRUE(expression.calls(1));
  EXPECT_FALSE(expression.calls(0));
  // Its name is a value's too, as it was before there was such a function.
  const PhExpression named("get * 2", kOwn);
  EXPECT_EQ(named.names(), std::vector<std::string>{"get"});
  EXPECT_FALSE(named.calls(0));
}

TEST(PhExpressionTest, CallsOnlyWhatIsAskedFor) {
  Notes notes;
  const auto rows = [&] {
    std::vector<double> made;
    for (const auto &call : notes.calls)
      made.push_back(call[1]);
    return made;
  };
  using Rows = std::vector<double>;
  const char *chosen = "a > 0 ? put(1, 0) : a < 0 ? put(2, 0) : put(3, 0)";
  EXPECT_DOUBLE_EQ(worked(chosen, {1.0}, notes), 1.0);
  EXPECT_EQ(rows(), Rows{1});
  EXPECT_DOUBLE_EQ(worked(chosen, {-1.0}, notes), 2.0);
  EXPECT_EQ(rows(), Rows{2});
  EXPECT_DOUBLE_EQ(worked(chosen, {0.0}, notes), 3.0);
  EXPECT_EQ(rows(), Rows{3});

  EXPECT_DOUBLE_EQ(worked("1 + (a && get(4))", {0.0}, notes), 1.0);
  EXPECT_EQ(rows(), Rows{});
  EXPECT_DOUBLE_EQ(worked("1 + (a && get(4))", {2.0}, notes), 2.0);
  EXPECT_EQ(rows(), Rows{4});
  EXPECT_DOUBLE_EQ(worked("1 + (a || get(4) || get(5))", {2.0}, notes), 2.0);
  EXPECT_EQ(rows(), Rows{});
  EXPECT_DOUBLE_EQ(worked("1 + (a || get(4) || get(5))", {0.0}, notes), 2.0);
  EXPECT_EQ(rows(), Rows{4});
  EXPECT_DOUBLE_EQ(worked("(a ? 1 : 2) + (a ? 10 : 20) * 2", {0.0}, notes),
                   42.0);
}

TEST(PhExpressionTest, SaysWhatIsWrongWithACall) {
  const auto why = [](const char *text) {
    return PhExpression(text, kOwn).error();
  };
  EXPECT_NE(why("put(1)").find("put(row, value)"), std::string::npos);
  EXPECT_NE(why("got(1)").find("no function got"), std::string::npos);
  EXPECT_FALSE(why("; get(1)").empty());
  EXPECT_FALSE(why("get(1);; get(2)").empty());
  EXPECT_FALSE(why("get(1; 2)").empty());
  EXPECT_EQ(why("get(1);"), "");
  // Elsewhere there are neither.
  EXPECT_NE(readError("a; b").find(";"), std::string::npos);
  EXPECT_NE(readError("get(1)").find("no function"), std::string::npos);
}
