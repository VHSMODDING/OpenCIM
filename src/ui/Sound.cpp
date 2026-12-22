// SPDX-License-Identifier: GPL-3.0-or-later
#include "ui/Sound.h"

#include "script/Interpreter.h"
#include "ui/UiEngine.h"

#include <algorithm>
#include <map>

namespace ocim::ui {

namespace {

using script::Interpreter;
using Args = std::vector<Value>;

const Value& arg(const Args& a, std::size_t i) {
    static const Value none;
    return i < a.size() ? a[i] : none;
}

/// A sound or a music of the scripts: load(), play(loop), stop(), volume.
class Sound : public Module {
public:
    Sound(UiEngine& engine, const char* name) : Module(engine, name) { visible = true; }
    ~Sound() override { stop(); }

    Value get(Interpreter& in, const std::string& name) override {
        if (name == "volume") return Value(static_cast<double>(volume_));
        if (name == "relative") return Value(relative_);
        if (name == "pitch") return Value(static_cast<double>(pitch_));
        if (name == "playing") return Value(playing());
        if (name == "length" || name == "currentPos") {
            const auto* output = engine.soundOutput();
            if (!output || !data_) return Value(0.0);
            if (name == "currentPos") return Value(id_ ? output->position(id_) : 0.0);
            if (duration_ < 0) duration_ = output->duration(data_);
            return Value(duration_);
        }
        if (name == "filename") return Value(path_);
        return Module::get(in, name);
    }
    void set(Interpreter& in, const std::string& name, const Value& v) override {
        if (name == "volume") {
            volume_ = static_cast<float>(std::clamp(v.toFloat(), 0.0, 1.0));
            if (SoundOutput* m = engine.soundOutput(); m && id_) m->setVolume(id_, volume_);
        } else if (name == "relative") {
            relative_ = v.truthy();
        } else if (name == "pitch") {
            pitch_ = static_cast<float>(v.toFloat());
        } else {
            Module::set(in, name, v);
        }
    }
    bool call(Interpreter& in, const std::string& name, const Args& a, Value& result) override {
        result = Value();
        if (name == "load") {
            stop();
            path_ = arg(a, 0).toString();
            while (!path_.empty() && path_.front() == '/') path_.erase(0, 1);
            duration_ = -1;
            data_ = engine.soundData(path_);
            result = Value(data_ != nullptr);
        } else if (name == "play") {
            // play(loop): music starts over only when it is not playing.
            const bool loop = arg(a, 0).truthy();
            if (loop && playing()) return true;
            stop();
            SoundOutput* m = engine.soundOutput();
            if (m && data_ && audible && engine.soundsEnabled()) id_ = m->start(data_, volume_, loop);
        } else if (name == "stop" || name == "pause") {
            stop();
        } else if (name == "clone") {
            auto c = std::make_shared<Sound>(engine, className().c_str());
            c->path_ = path_;
            c->data_ = data_;
            c->pitch_ = pitch_;
            c->duration_ = duration_;
            c->volume_ = volume_;
            c->relative_ = relative_;
            c->attach(parent());
            result = Value(std::static_pointer_cast<script::Object>(c));
        } else {
            return Module::call(in, name, a, result);
        }
        return true;
    }
    void destroy() override {
        stop();
        Module::destroy();
    }

private:
    bool playing() const {
        const SoundOutput* m = engine.soundOutput();
        return m && id_ && m->playing(id_);
    }
    void stop() {
        if (SoundOutput* m = engine.soundOutput(); m && id_) m->stop(id_);
        id_ = 0;
    }

    double duration_ = -1;
    std::string path_;
    std::shared_ptr<const Bytes> data_;
    std::uint32_t id_ = 0;
    float volume_ = 1, pitch_ = 1;
    bool relative_ = false;
};

/// Where the ears are, and the volume of everything.
class Listener : public Module {
public:
    explicit Listener(UiEngine& engine) : Module(engine, "Listener") {}
    void set(Interpreter& in, const std::string& name, const Value& v) override {
        Module::set(in, name, v);
        if (name == "volume") engine.setListenerVolume(static_cast<float>(v.toFloat()));
    }
};

} // namespace

void installSounds(UiEngine& engine) {
    Interpreter& in = engine.interpreter();
    const auto parentOf = [](const Value& v) { return std::dynamic_pointer_cast<Module>(v.object()); };
    in.define("new_sound", [&engine, parentOf](Interpreter&, const Args& a) {
        auto s = std::make_shared<Sound>(engine, "Sound");
        s->attach(parentOf(arg(a, 0)));
        return Value(std::static_pointer_cast<script::Object>(s));
    });
    in.define("new_music", [&engine, parentOf](Interpreter&, const Args& a) {
        auto s = std::make_shared<Sound>(engine, "Music");
        s->attach(parentOf(arg(a, 0)));
        return Value(std::static_pointer_cast<script::Object>(s));
    });
    in.define("new_listener", [&engine](Interpreter&, const Args&) {
        return Value(std::static_pointer_cast<script::Object>(std::make_shared<Listener>(engine)));
    });
    in.define("enable_sounds", [&engine](Interpreter&, const Args&) {
        engine.enableSounds(true);
        return Value(true);
    });
    in.define("disable_sounds", [&engine](Interpreter&, const Args&) {
        engine.enableSounds(false);
        return Value();
    });
    in.define("set_audio_volume", [&engine](Interpreter&, const Args& a) {
        engine.setMasterVolume(static_cast<float>(arg(a, 0).toFloat()));
        return Value();
    });
    const auto names = [](Interpreter&, const Args&) {
        auto l = std::make_shared<script::List>();
        l->items.emplace_back("Default");
        return Value(l);
    };
    in.define("audio_devices", names);
    in.define("audio_speakers", names);
}

} // namespace ocim::ui
