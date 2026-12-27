// Godot classes over the native core: voice banks (.tvb), bark banks (.tbb), voice/babble/bark rendering,
// and continuous real-time stereo ambient + bard streams from tare.tools.tune.
#pragma once

#include <vector>

#include <godot_cpp/classes/audio_stream_generator_playback.hpp>
#include <godot_cpp/classes/audio_stream_wav.hpp>
#include <godot_cpp/classes/ref_counted.hpp>
#include <godot_cpp/variant/dictionary.hpp>
#include <godot_cpp/variant/packed_float32_array.hpp>
#include <godot_cpp/variant/packed_vector2_array.hpp>
#include <godot_cpp/variant/string.hpp>

#include "tare_stream.h"
#include "tare_tune.h"

namespace godot {

// A voice bank exported by tare.tools.tune.speech.tvb.export: the frames a planned line is rebuilt from.
class TareVoiceBank : public RefCounted {
    GDCLASS(TareVoiceBank, RefCounted)

    tt_bank *bank_ = nullptr;
    String name_;
    double tract_ = 1.0;
    int64_t frames_ = 0;

protected:
    static void _bind_methods();

public:
    ~TareVoiceBank() override;
    Error load(const String &path);
    String get_bank_name() const { return name_; }
    double get_tract() const { return tract_; }
    int64_t get_frames() const { return frames_; }
    bool has_plan() const { return bank_ && tt_bank_has_plan(bank_) != 0; }
    const tt_bank *handle() const { return bank_; }
};

// A compact binary bark bank (.tbb) exported by tare.tools.tune.speech.tbb.
class TareBarkBank : public RefCounted {
    GDCLASS(TareBarkBank, RefCounted)

    tt_barks *barks_ = nullptr;

protected:
    static void _bind_methods();

public:
    ~TareBarkBank() override;
    Error load(const String &path);
    int64_t get_clip_count() const;
    const tt_barks *handle() const { return barks_; }
};

// Renders voice specs, real-time procedural babble, and vocoded emote barks from tare.tools.tune.
class TareSound : public RefCounted {
    GDCLASS(TareSound, RefCounted)

    Dictionary banks_;   // name -> TareVoiceBank
    Ref<TareBarkBank> bark_bank_;

protected:
    static void _bind_methods();

public:
    void add_bank(const Ref<TareVoiceBank> &bank);
    void set_bark_bank(const Ref<TareBarkBank> &bank);
    PackedFloat32Array render_samples(const Variant &spec, int64_t sample_rate, const Dictionary &knobs) const;
    Ref<AudioStreamWAV> render(const Variant &spec, int64_t sample_rate, const Dictionary &knobs) const;
    PackedFloat32Array render_babble_samples(const Variant &params, int64_t sample_rate) const;
    Ref<AudioStreamWAV> render_babble(const Variant &params, int64_t sample_rate) const;
    PackedFloat32Array render_bark_samples(const Variant &params, int64_t sample_rate) const;
    Ref<AudioStreamWAV> render_bark(const Variant &params, int64_t sample_rate) const;
    PackedFloat32Array render_speech_natural_samples(const String &bank_name, const Variant &params,
                                                     int64_t sample_rate) const;
    Ref<AudioStreamWAV> render_speech_natural(const String &bank_name, const Variant &params,
                                              int64_t sample_rate) const;
    PackedFloat32Array render_babble_natural_samples(const String &bank_name, const Variant &params,
                                                     int64_t sample_rate) const;
    Ref<AudioStreamWAV> render_babble_natural(const String &bank_name, const Variant &params,
                                              int64_t sample_rate) const;
    PackedFloat32Array render_singing_samples(const String &bank_name, const Variant &params,
                                              int64_t sample_rate) const;
    Ref<AudioStreamWAV> render_singing(const String &bank_name, const Variant &params, int64_t sample_rate) const;
};

// Stateful block-streaming stereo ambient engine (wind, foliage, water, rain, fire, birds/danger, hearth, forge).
class TareAmbientStream : public RefCounted {
    GDCLASS(TareAmbientStream, RefCounted)

    tt_ambient *stream_ = nullptr;
    int32_t sample_rate_ = 48000;
    std::vector<float> scratch_;
    PackedVector2Array frame_buf_;

protected:
    static void _bind_methods();

public:
    ~TareAmbientStream() override;
    Error configure(int64_t seed, int64_t sample_rate);
    void reset(int64_t seed);
    Error set_params(const Variant &params);
    PackedVector2Array render_frames(int64_t n_frames);
    int64_t push_to_playback(const Ref<AudioStreamGeneratorPlayback> &playback, int64_t max_frames);
    int64_t get_sample_rate() const { return sample_rate_; }
};

// Stateful block-streaming lean 2-4 voice medieval procedural bard engine.
class TareBardStream : public RefCounted {
    GDCLASS(TareBardStream, RefCounted)

    tt_bard *stream_ = nullptr;
    int32_t sample_rate_ = 48000;
    std::vector<float> scratch_;
    PackedVector2Array frame_buf_;

protected:
    static void _bind_methods();

public:
    ~TareBardStream() override;
    Error configure_stream(int64_t seed, int64_t sample_rate);
    void reset(int64_t seed);
    Error set_params(const Variant &params);
    PackedVector2Array render_frames(int64_t n_frames);
    int64_t push_to_playback(const Ref<AudioStreamGeneratorPlayback> &playback, int64_t max_frames);
    int64_t get_sample_rate() const { return sample_rate_; }
};

}  // namespace godot
