// SPDX-License-Identifier: GPL-3.0-or-later
// Small scripts written for the tests, in the language of the game's scripts.
#include "script/Interpreter.h"

#include <doctest/doctest.h>

#include <algorithm>
#include <map>

using namespace ocim;
using namespace ocim::script;

namespace {

struct Fixture {
    Interpreter in;
    std::map<std::string, std::string> files;
    std::vector<std::string> said;
    Fixture() {
        in.reader = [this](const std::string& p) -> std::optional<std::string> {
            const auto it = files.find(p);
            return it == files.end() ? std::nullopt : std::optional<std::string>(it->second);
        };
        in.log = [this](const std::string& s) { said.push_back(s); };
        in.define("max", [](Interpreter&, const std::vector<Value>& a) { return a[0].toFloat() >= a[1].toFloat() ? a[0] : a[1]; });
    }
    std::shared_ptr<Object> run(const std::string& source) { return in.run(source, "test.script"); }
    Value var(const std::shared_ptr<Object>& o, const std::string& n) { return o->variables.at(n); }
};

/// An engine object with one property and one method, and events.
struct Thing : Object {
    std::int64_t width = 0;
    std::string className() const override { return "Thing"; }
    Value get(Interpreter& in, const std::string& n) override { return n == "width" ? Value(width) : Object::get(in, n); }
    void set(Interpreter& in, const std::string& n, const Value& v) override {
        if (n == "width") width = v.toInt();
        else Object::set(in, n, v);
    }
    bool call(Interpreter&, const std::string& n, const std::vector<Value>& a, Value& r) override {
        if (n != "grow") return false;
        width += a.empty() ? 1 : a[0].toInt();
        r = Value(width);
        return true;
    }
};

} // namespace

TEST_CASE("scripts compute, loop and call their functions") {
    Fixture f;
    const auto o = f.run(R"(
function add($a, $b = 10) { return $a + $b; }
$x = add(1, 2) * 2;
$y = add(5);
$s = "n=" + $x;
$list = [1, 2, 3];
$list[] = 4;
$sum = 0;
foreach ($list) $sum += current;
$back = "";
foreach_reverse ($list) { if (current == 2) continue; $back += current; }
$m = map ["a", 1, "b", 2];
$k = "";
foreach (keys $m) $k += current;
$i = 0;
while ($i < 5) { $i++; if ($i == 3) break; }
for ($j = 0; $j < 4; $j++) ;
$t = $j > 3 ? "big" : "small";
$len = #$list;
$d1 = defined $nothing;
$d2 = defined $x;
$def = $nothing.$deeper : 42;
$c = 'a';
$n = null;
$dn = defined $n;
$mk = $m["zz"] : 5;
$um = MAIN_MISSING.$x : 6;
$hex = 0x10 | 1;
$div = 7 / 2;
$real = 7 / 2.0;
$happy = map ["a", 1.0, "b", 2.0];
foreach ($happy) current += 0.5;
$doubled = [1, 2, 3];
foreach_reverse ($doubled) current = current * 2;
)");
    REQUIRE(o);
    CHECK(f.in.errors().empty());
    CHECK(f.var(o, "x").toInt() == 6);
    CHECK(f.var(o, "y").toInt() == 15);
    CHECK(f.var(o, "s").string() == "n=6");
    CHECK(f.var(o, "sum").toInt() == 10);
    CHECK(f.var(o, "back").string() == "431");
    CHECK(f.var(o, "k").string() == "ab");
    CHECK(f.var(o, "i").toInt() == 3);
    CHECK(f.var(o, "j").toInt() == 4);
    CHECK(f.var(o, "t").string() == "big");
    CHECK(f.var(o, "len").toInt() == 4);
    CHECK_FALSE(f.var(o, "d1").truthy());
    CHECK(f.var(o, "d2").truthy());
    CHECK(f.var(o, "def").toInt() == 42);
    CHECK(f.var(o, "c").toInt() == 'a');
    CHECK(f.var(o, "dn").truthy());
    CHECK(f.var(o, "mk").toInt() == 5);
    CHECK(f.var(o, "um").toInt() == 6);
    CHECK(f.var(o, "hex").toInt() == 17);
    CHECK(f.var(o, "div").toInt() == 3);
    CHECK(f.var(o, "real").toFloat() == doctest::Approx(3.5));
    // Writing `current` changes the item (scenario.script raises every group's happiness so).
    CHECK(f.var(o, "happy").map()->find(Value("b"))->toFloat() == doctest::Approx(2.5));
    CHECK(f.var(o, "doubled").list()->items[0].toInt() == 2);
    CHECK(f.var(o, "doubled").list()->items[2].toInt() == 6);
}

TEST_CASE("with, events, macros and engine objects") {
    Fixture f;
    auto thing = std::make_shared<Thing>();
    f.in.globals["thing"] = Value(std::static_pointer_cast<Object>(thing));
    f.in.define("new_thing", [](Interpreter&, const std::vector<Value>&) { return Value(std::static_pointer_cast<Object>(std::make_shared<Thing>())); });
    const auto o = f.run(R"(
with ($t = $thing) {
  .width = 5;
  .grow(2);
  .$label = "hello";
  $same = current == $thing;
  event .clicked::["left"]($n) { $clicks += $n; .grow(); }
}
$clicks = 0;
$picked = 0;
function pick($a, $b) { $picked = $a + $b; }
$m = macro($t.width, 3) :: pick($0, $1);
$thing.width = 1;
)");
    REQUIRE(o);
    CHECK(f.in.errors().empty());
    CHECK(thing->width == 1);
    CHECK(thing->variables.at("label").string() == "hello");
    CHECK(f.var(o, "same").truthy());
    // The macro took the width when it was made: 7.
    f.in.call(o->variables.at("m"));
    CHECK(f.var(o, "picked").toInt() == 10);
    CHECK(f.in.fire(thing, "clicked", Value("right"), {Value(1)}) == 0);
    CHECK(f.in.fire(thing, "clicked", Value("left"), {Value(4)}) == 1);
    CHECK(f.var(o, "clicks").toInt() == 4);
    CHECK(thing->width == 2);
}

TEST_CASE("delete and echo take a member of the current object") {
    Fixture f;
    auto thing = std::make_shared<Thing>();
    auto part = std::make_shared<Thing>();
    thing->variables["part"] = Value(std::static_pointer_cast<Object>(part));
    thing->variables["label"] = Value("hello");
    f.in.globals["thing"] = Value(std::static_pointer_cast<Object>(thing));
    f.run("with ($thing) { delete .$part; echo .$label; }");
    CHECK(f.in.errors().empty());
    CHECK(part->destroyed);
    REQUIRE(f.said.size() == 1);
    CHECK(f.said[0] == "hello");
}

TEST_CASE("threads wait, skip frames, pause and stop") {
    Fixture f;
    const auto o = f.run(R"(
resume "game";
$ticks = 0;
$done = false;
$t = thread "game" :: {
  wait 1.0;
  loop { $ticks++; $dt = skip_frame; if ($ticks == 3) break; }
  $done = true;
};
$u = thread :: loop { $other = skip_frame; };
)");
    REQUIRE(o);
    CHECK(f.in.errors().empty());
    f.in.update(0.5); // starts at the next frame: waits a second from there
    CHECK(f.var(o, "ticks").toInt() == 0);
    f.in.update(1.0); // the second is over: first tick, then a frame
    CHECK(f.var(o, "ticks").toInt() == 1);
    f.run("pause \"game\";");
    f.in.update(0.1);
    CHECK(f.var(o, "ticks").toInt() == 1);
    f.run("resume \"game\";");
    f.in.update(0.1);
    f.in.update(0.1);
    CHECK(f.var(o, "ticks").toInt() == 3);
    f.in.update(0.1); // back from its last frame, it leaves the loop
    CHECK(f.var(o, "done").truthy());
    CHECK_FALSE(f.var(o, "t").truthy()); // finished: the thread object is gone
    CHECK(f.var(o, "dt").toFloat() == doctest::Approx(0.1));
    CHECK(f.var(o, "u").truthy());
    f.in.run("delete $u;", "stop.script", o);
    f.in.update(0.1);
    CHECK(f.in.threadCount() == 0);
}

TEST_CASE("a named group of threads waits until it is resumed") {
    Fixture f;
    const auto o = f.run(R"(
$ran = false;
thread "later" :: { $ran = true; };
)");
    REQUIRE(o);
    f.in.update(0.1);
    f.in.update(0.1);
    CHECK_FALSE(f.var(o, "ran").truthy());
    f.run("resume \"later\";");
    f.in.update(0.1);
    CHECK(f.var(o, "ran").truthy());
}

TEST_CASE("loaded scripts keep their own variables and functions") {
    Fixture f;
    f.files["ui/lib.script"] = "$name = \"lib\"; function twice($v) { return $v * 2; } $more = load \"extra.script\";";
    f.files["ui/extra.script"] = "$x = 7;";
    const auto o = f.run(R"(
$lib = load "/ui/lib.script";
$r = $lib.twice(21);
$n = $lib.$name;
$x = $lib.$more.$x;
$err = $lib.$missing : "none";
)");
    REQUIRE(o);
    CHECK(f.in.errors().empty());
    CHECK(f.var(o, "r").toInt() == 42);
    CHECK(f.var(o, "n").string() == "lib");
    CHECK(f.var(o, "x").toInt() == 7);
    CHECK(f.var(o, "err").string() == "none");
    // An error stops the script and is reported with its line.
    f.run("$a = 1;\n$b = $nothing.grow();\n$c = 3;");
    REQUIRE(f.in.errors().size() == 1);
    CHECK(f.in.errors()[0].find("test.script:2") != std::string::npos);
}

TEST_CASE("global variables declared in a function and read by a handler") {
    Fixture f;
    const auto o = f.run(R"(
$toLoad = [];
function prepare($list) {
  $toLoad = $list;
  global $position = 0;
  global $total = 0.0;
  for ($i = 0; $i < #$toLoad / 2; ++$i) $total += $toLoad[$i * 2 + 1];
}
function next() {
  $name = $toLoad[$position++];
  global $time = $toLoad[$position++];
  $seen += $name + "=" + $time + ";";
}
$seen = "";
prepare(["a", 1.5, "b", 2.5]);
next();
next();
)");
    REQUIRE(o);
    CHECK(f.in.errors().empty());
    CHECK(f.var(o, "seen").string() == "a=1.5;b=2.5;");
    CHECK(f.var(o, "total").toFloat() == doctest::Approx(4.0));
}

TEST_CASE("a variable a function sets is its own unless the script has it") {
    Fixture f;
    const auto o = f.run(R"(
$shared = 1;
function work() {
  $shared = 2;   // the script's
  $mine = 3;     // the function's own
  local $hidden = 4;
  global $made = 5;
  return $mine;
}
$hidden = 0;
$r = work();
$d1 = defined $mine;
)");
    REQUIRE(o);
    CHECK(f.in.errors().empty());
    CHECK(f.var(o, "shared").toInt() == 2);
    CHECK(f.var(o, "r").toInt() == 3);
    CHECK_FALSE(f.var(o, "d1").truthy());
    CHECK(f.var(o, "hidden").toInt() == 0);
    CHECK(f.var(o, "made").toInt() == 5);
}

TEST_CASE("a thread started in a loop keeps the values of that turn") {
    Fixture f;
    const auto o = f.run(R"(
function start($list) {
  foreach ($list) {
    $d = current;
    thread :: { wait 0.1; $out += $d; };
  }
}
$out = "";
start(["a", "b"]);
)");
    REQUIRE(o);
    for (int i = 0; i < 5; ++i) f.in.update(0.1);
    CHECK(f.in.errors().empty());
    CHECK(f.var(o, "out").string() == "ab");
}

TEST_CASE("each object is a key of its own in a map") {
    Fixture f;
    f.in.define("thing", [](Interpreter&, const std::vector<Value>&) { return Value(std::static_pointer_cast<Object>(std::make_shared<Thing>())); });
    const auto o = f.run(R"(
$m = map [];
$a = thing();
$b = thing();
$m[$a] = 1;
$other = defined $m[$b];
$m[$b] = 2;
$sum = $m[$a] * 10 + $m[$b];
)");
    REQUIRE(o);
    CHECK(f.in.errors().empty());
    CHECK_FALSE(f.var(o, "other").truthy());
    CHECK(f.var(o, "sum").toInt() == 12);
}

#include "ui/Text.h"

TEST_CASE("number patterns print integers with fixed decimals") {
    using ocim::ui::expandPattern;
    CHECK(expandPattern("%it d,20", {Value(std::int64_t{1800000})}) == "18 000,00");
    CHECK(expandPattern("%it,d.20", {Value(std::int64_t{-123456})}) == "-1,234.56");
    CHECK(expandPattern("%ip20", {Value(std::int64_t{7})}) == "07");
    CHECK(expandPattern("%0 %%", {Value(std::int64_t{5})}) == "5 %");
}

TEST_CASE("a value given by reference is written back after a wait") {
    // As mainmenu.script's showDialog hands @$value to ui.script's, which waits for the player.
    Fixture f;
    const auto o = f.run(R"(
$answer = 0;
function ask($text, $value = "") {
  wait_until $answer != 0;
  $value = "t1";
  return true;
}
function dialog() {
  $value = "";
  loop {
    $result = ask("x", @$value);
    if ($result) break;
  }
  echo "got " + $value;
}
thread :: dialog();
)");
    REQUIRE(o);
    f.in.update(0.1);
    f.in.update(0.1);
    f.in.run("$answer = 1;", "answer.script", o);
    f.in.update(0.1);
    f.in.update(0.1);
    CHECK(f.in.errors().empty());
    CHECK(std::find(f.said.begin(), f.said.end(), "got t1") != f.said.end());
}

TEST_CASE("exported variables go into a copy of the object's own script") {
    // scenario.script saves a scenario so, then calls its functions from the saved file.
    Fixture f;
    f.in.writer = [&](const std::string& p, const std::string& text, bool) {
        f.files[p] = text;
        return true;
    };
    f.files["level.scenario"] = "$money = 100;\n$cityID = \"amsterdam\";\nfunction mainloop($p) { return 7; }\n";
    const auto o = f.run(R"(
$s = load "/level.scenario";
$s.$money = 250;
$s.exportVariablesTo("memory/saved.scenario", "money");
)");
    REQUIRE(o);
    CHECK(f.in.errors().empty());
    const std::string& saved = f.files["memory/saved.scenario"];
    CHECK(saved.find("$money = 250;") != std::string::npos);
    CHECK(saved.find("$money = 100;") == std::string::npos);
    CHECK(saved.find("$cityID = \"amsterdam\";") != std::string::npos);
    CHECK(saved.find("function mainloop") != std::string::npos);
}

TEST_CASE("an event reaches only the handlers set before it") {
    // Esc in the game opens the pause menu, which sets its own Esc handler:
    // that one must wait for the next key, or the menu closes at once.
    Fixture f;
    auto game = std::make_shared<Thing>();
    auto menu = std::make_shared<Thing>();
    f.in.globals["game"] = Value(std::static_pointer_cast<Object>(game));
    f.in.globals["menu"] = Value(std::static_pointer_cast<Object>(menu));
    const auto o = f.run(R"(
$opened = 0;
$closed = 0;
event $game.keyDown::["Esc"]() {
  $opened++;
  event $menu.keyDown::["Esc"]() $closed++;
}
)");
    REQUIRE(o);
    const std::uint64_t before = f.in.handlerSerial();
    CHECK(f.in.fire(game, "keyDown", Value("Esc"), {}, before) == 1);
    CHECK(f.in.fire(menu, "keyDown", Value("Esc"), {}, before) == 0);
    CHECK(f.var(o, "closed").toInt() == 0);
    CHECK(f.in.fire(menu, "keyDown", Value("Esc")) == 1);
    CHECK(f.var(o, "closed").toInt() == 1);
}

TEST_CASE("a function called on a script object reads that object's variables") {
    Fixture f;
    f.files["a.script"] = R"(
MAIN.$a = this;
with ($sound = new_thing()) { .width = 3; }
function done() { return $sound.width; }
)";
    f.in.define("new_thing", [](Interpreter&, const std::vector<Value>&) { return Value(std::static_pointer_cast<Object>(std::make_shared<Thing>())); });
    f.in.constant("MAIN", Value(std::static_pointer_cast<Object>(std::make_shared<Thing>())));
    const auto o = f.run(R"(
load "/a.script";
$w = MAIN.$a.done();
)");
    REQUIRE(o);
    for (const auto& e : f.in.errors()) FAIL_CHECK(e);
    CHECK(f.var(o, "w").toInt() == 3);
    CHECK(f.in.evaluate("return (MAIN.$a.done());", "eval", nullptr).toInt() == 3);
}

TEST_CASE("getFunction gives only the object's own functions") {
    // scenario.script asks each part of a scenario for its own callbacks;
    // a part it loaded must not answer with scenario.script's.
    Fixture f;
    f.files["part.script"] = "function own() { return 1; }\n";
    const auto o = f.run(R"(
function shared() { return 2; }
$part = load "/part.script";
$own = defined $part.getFunction("own");
$shared = defined $part.getFunction("shared");
)");
    REQUIRE(o);
    for (const auto& e : f.in.errors()) FAIL_CHECK(e);
    CHECK(f.var(o, "own").truthy());
    CHECK_FALSE(f.var(o, "shared").truthy());
}
