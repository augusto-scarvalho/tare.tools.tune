#include "tare_sound.h"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <string>
#include <vector>

#include <godot_cpp/classes/file_access.hpp>
#include <godot_cpp/classes/json.hpp>
#include <godot_cpp/core/class_db.hpp>
#include <godot_cpp/variant/array.hpp>
#include <godot_cpp/variant/packed_byte_array.hpp>
#include <godot_cpp/variant/vector2.hpp>

namespace godot {

namespace {

String variant_to_json(const Variant &value) {
    return value.get_type() == Variant::STRING ? String(value) : JSON::stringify(value, "", false, true);
}

Ref<AudioStreamWAV> samples_to_wav(const PackedFloat32Array &samples, int64_t sample_rate, bool looping = false) {
    if (samples.is_empty()) return Ref<AudioStreamWAV>();
    PackedByteArray data;
    data.resize(samples.size() * 2);
    uint8_t *w = data.ptrw();
    for (int64_t k = 0; k < samples.size(); ++k) {
        const auto v = static_cast<int16_t>(std::lrint(std::clamp(samples[k], -1.0f, 1.0f) * 32767.0f));
        w[2 * k] = static_cast<uint8_t>(v & 0xFF);
        w[2 * k + 1] = static_cast<uint8_t>((v >> 8) & 0xFF);
    }
    Ref<AudioStreamWAV> stream;
    stream.instantiate();
    stream->set_format(AudioStreamWAV::FORMAT_16_BITS);
    stream->set_mix_rate(static_cast<int32_t>(sample_rate));
    stream->set_stereo(false);
    stream->set_data(data);
    if (looping) {
        stream->set_loop_mode(AudioStreamWAV::LOOP_FORWARD);
        stream->set_loop_begin(0);
        stream->set_loop_end(samples.size());
    }
    return stream;
}

}  // namespace

// -- TareVoiceBank -------------------------------------------------------------------------------------------------

void TareVoiceBank::_bind_methods() {
    ClassDB::bind_method(D_METHOD("load", "path"), &TareVoiceBank::load);
    ClassDB::bind_method(D_METHOD("get_bank_name"), &TareVoiceBank::get_bank_name);
    ClassDB::bind_method(D_METHOD("get_tract"), &TareVoiceBank::get_tract);
    ClassDB::bind_method(D_METHOD("get_frames"), &TareVoiceBank::get_frames);
    ClassDB::bind_method(D_METHOD("has_plan"), &TareVoiceBank::has_plan);
}

TareVoiceBank::~TareVoiceBank() { tt_bank_free(bank_); }

Error TareVoiceBank::load(const String &path) {
    Ref<FileAccess> f = FileAccess::open(path, FileAccess::READ);
    ERR_FAIL_COND_V_MSG(f.is_null(), ERR_FILE_CANT_OPEN, String("Cannot open the voice bank ") + path);
    const String magic = f->get_buffer(4).get_string_from_ascii();
    ERR_FAIL_COND_V_MSG(magic != String("TVB1") && magic != String("TVB2"), ERR_FILE_UNRECOGNIZED,
                        path + String(" is not a voice bank (.tvb)"));
    const uint32_t n = f->get_32();
    const Dictionary head = JSON::parse_string(f->get_buffer(n).get_string_from_utf8());
    ERR_FAIL_COND_V_MSG(head.is_empty(), ERR_FILE_CORRUPT, String("Bad header in ") + path);
    const int64_t frames = head["frames"], bands = head["bands"];
    std::vector<float> f0;
    std::vector<uint8_t> env, ap;
    std::string plan_json;
    const Array sections = head["sections"];
    for (int64_t i = 0; i < sections.size(); ++i) {
        const Dictionary s = sections[i];
        const int64_t size = s["size"], packed = s["packed"];
        const PackedByteArray raw = f->get_buffer(packed).decompress(size, FileAccess::COMPRESSION_DEFLATE);
        ERR_FAIL_COND_V_MSG(raw.size() != size, ERR_FILE_CORRUPT, String("Bad section in ") + path);
        const String name = s["name"], type = s["type"];
        const uint8_t *p = raw.ptr();
        if (name == "f0") {
            f0.resize(frames);
            std::memcpy(f0.data(), p, frames * sizeof(float));
        } else if (name == "env") {
            env.assign(p, p + size);
            if (type == "uint8 delta")
                for (int64_t k = bands; k < size; ++k) env[k] = static_cast<uint8_t>(env[k] + env[k - bands]);
        } else if (name == "ap") {
            ap.assign(p, p + size);
        } else if (name == "plan") {
            plan_json.assign(reinterpret_cast<const char *>(p), static_cast<size_t>(size));
        }
    }
    ERR_FAIL_COND_V_MSG(f0.empty() || env.empty() || ap.empty(), ERR_FILE_CORRUPT,
                        String("Missing frames in ") + path);
    tt_bank *next = tt_bank_new(static_cast<int32_t>(frames), static_cast<int32_t>(bands), f0.data(), env.data(),
                                ap.data());
    ERR_FAIL_NULL_V_MSG(next, ERR_INVALID_DATA, String("Cannot use the voice bank ") + path);
    if (!plan_json.empty()) {
        if (tt_bank_set_plan(next, plan_json.c_str()) != 0) {
            tt_bank_free(next);
            ERR_FAIL_V_MSG(ERR_FILE_CORRUPT, String("tare.tools.tune: ") + String::utf8(tt_last_error()));
        }
    }
    tt_bank_free(bank_);
    bank_ = next;
    name_ = head["name"];
    tract_ = head.get("tract", 1.0);
    frames_ = frames;
    return OK;
}

// -- TareBarkBank --------------------------------------------------------------------------------------------------

void TareBarkBank::_bind_methods() {
    ClassDB::bind_method(D_METHOD("load", "path"), &TareBarkBank::load);
    ClassDB::bind_method(D_METHOD("get_clip_count"), &TareBarkBank::get_clip_count);
}

TareBarkBank::~TareBarkBank() { tt_barks_free(barks_); }

Error TareBarkBank::load(const String &path) {
    const PackedByteArray bytes = FileAccess::get_file_as_bytes(path);
    ERR_FAIL_COND_V_MSG(bytes.is_empty(), ERR_FILE_CANT_OPEN, String("Cannot open the bark bank ") + path);
    tt_barks *loaded = tt_barks_load_memory(bytes.ptr(), static_cast<int32_t>(bytes.size()));
    ERR_FAIL_NULL_V_MSG(loaded, ERR_INVALID_DATA,
                        String("tare.tools.tune: ") + String::utf8(tt_last_error()));
    tt_barks_free(barks_);
    barks_ = loaded;
    return OK;
}

int64_t TareBarkBank::get_clip_count() const {
    return barks_ ? tt_barks_count(barks_) : 0;
}

// -- TareSound -----------------------------------------------------------------------------------------------------

void TareSound::_bind_methods() {
    ClassDB::bind_method(D_METHOD("add_bank", "bank"), &TareSound::add_bank);
    ClassDB::bind_method(D_METHOD("set_bark_bank", "bank"), &TareSound::set_bark_bank);
    ClassDB::bind_method(D_METHOD("render_samples", "spec", "sample_rate", "knobs"), &TareSound::render_samples,
                         DEFVAL(48000), DEFVAL(Dictionary()));
    ClassDB::bind_method(D_METHOD("render", "spec", "sample_rate", "knobs"), &TareSound::render, DEFVAL(48000),
                         DEFVAL(Dictionary()));
    ClassDB::bind_method(D_METHOD("render_babble_samples", "params", "sample_rate"),
                         &TareSound::render_babble_samples, DEFVAL(48000));
    ClassDB::bind_method(D_METHOD("render_babble", "params", "sample_rate"), &TareSound::render_babble, DEFVAL(48000));
    ClassDB::bind_method(D_METHOD("render_bark_samples", "params", "sample_rate"),
                         &TareSound::render_bark_samples, DEFVAL(48000));
    ClassDB::bind_method(D_METHOD("render_bark", "params", "sample_rate"), &TareSound::render_bark, DEFVAL(48000));
    ClassDB::bind_method(D_METHOD("render_speech_natural_samples", "bank_name", "params", "sample_rate"),
                         &TareSound::render_speech_natural_samples, DEFVAL(48000));
    ClassDB::bind_method(D_METHOD("render_speech_natural", "bank_name", "params", "sample_rate"),
                         &TareSound::render_speech_natural, DEFVAL(48000));
    ClassDB::bind_method(D_METHOD("render_babble_natural_samples", "bank_name", "params", "sample_rate"),
                         &TareSound::render_babble_natural_samples, DEFVAL(48000));
    ClassDB::bind_method(D_METHOD("render_babble_natural", "bank_name", "params", "sample_rate"),
                         &TareSound::render_babble_natural, DEFVAL(48000));
    ClassDB::bind_method(D_METHOD("render_singing_samples", "bank_name", "params", "sample_rate"),
                         &TareSound::render_singing_samples, DEFVAL(48000));
    ClassDB::bind_method(D_METHOD("render_singing", "bank_name", "params", "sample_rate"),
                         &TareSound::render_singing, DEFVAL(48000));
}

void TareSound::add_bank(const Ref<TareVoiceBank> &bank) {
    ERR_FAIL_COND_MSG(bank.is_null() || !bank->handle(), "Load the voice bank before adding it");
    banks_[bank->get_bank_name()] = bank;
}

void TareSound::set_bark_bank(const Ref<TareBarkBank> &bank) {
    ERR_FAIL_COND_MSG(bank.is_null() || !bank->handle(), "Load the bark bank before setting it");
    bark_bank_ = bank;
}

PackedFloat32Array TareSound::render_samples(const Variant &spec, int64_t sample_rate, const Dictionary &knobs) const {
    ERR_FAIL_COND_V_MSG(spec.get_type() != Variant::STRING && spec.get_type() != Variant::DICTIONARY,
                        PackedFloat32Array(), "A voice spec is its JSON text or the parsed Dictionary");
    const CharString json = variant_to_json(spec).utf8();
    const CharString knob_text = knobs.is_empty() ? CharString() : JSON::stringify(knobs, "", false, true).utf8();
    std::vector<const tt_bank *> handles;
    std::vector<CharString> names;
    const Array keys = banks_.keys();
    for (int64_t i = 0; i < keys.size(); ++i) {
        const Ref<TareVoiceBank> bank = banks_[keys[i]];
        handles.push_back(bank->handle());
        names.push_back(String(keys[i]).utf8());
    }
    std::vector<const char *> name_ptrs;
    for (const CharString &n : names) name_ptrs.push_back(n.get_data());
    float *out = nullptr;
    int32_t n = 0;
    const int32_t status = tt_render_voice(json.get_data(), knobs.is_empty() ? nullptr : knob_text.get_data(),
                                           handles.data(), name_ptrs.data(),
                                           static_cast<int32_t>(handles.size()), static_cast<int32_t>(sample_rate),
                                           &out, &n);
    ERR_FAIL_COND_V_MSG(status != 0, PackedFloat32Array(),
                        String("tare.tools.tune: ") + String::utf8(tt_last_error()));
    PackedFloat32Array samples;
    samples.resize(n);
    std::memcpy(samples.ptrw(), out, static_cast<size_t>(n) * sizeof(float));
    tt_free(out);
    return samples;
}

Ref<AudioStreamWAV> TareSound::render(const Variant &spec, int64_t sample_rate, const Dictionary &knobs) const {
    const PackedFloat32Array samples = render_samples(spec, sample_rate, knobs);
    const Dictionary fields =
        spec.get_type() == Variant::STRING ? Dictionary(JSON::parse_string(spec)) : Dictionary(spec);
    return samples_to_wav(samples, sample_rate, static_cast<double>(fields.get("loop", 0.0)) > 0);
}

PackedFloat32Array TareSound::render_babble_samples(const Variant &params, int64_t sample_rate) const {
    ERR_FAIL_COND_V_MSG(params.get_type() != Variant::STRING && params.get_type() != Variant::DICTIONARY,
                        PackedFloat32Array(), "Babble params must be JSON text or a Dictionary");
    const CharString json = variant_to_json(params).utf8();
    float *out = nullptr;
    int32_t n = 0;
    const int32_t status = tt_render_babble(json.get_data(), static_cast<int32_t>(sample_rate), &out, &n);
    ERR_FAIL_COND_V_MSG(status != 0, PackedFloat32Array(),
                        String("tare.tools.tune: ") + String::utf8(tt_last_error()));
    PackedFloat32Array samples;
    samples.resize(n);
    std::memcpy(samples.ptrw(), out, static_cast<size_t>(n) * sizeof(float));
    tt_free(out);
    return samples;
}

Ref<AudioStreamWAV> TareSound::render_babble(const Variant &params, int64_t sample_rate) const {
    return samples_to_wav(render_babble_samples(params, sample_rate), sample_rate, false);
}

PackedFloat32Array TareSound::render_bark_samples(const Variant &params, int64_t sample_rate) const {
    ERR_FAIL_COND_V_MSG(bark_bank_.is_null() || !bark_bank_->handle(), PackedFloat32Array(),
                        "Set a loaded TareBarkBank before rendering barks");
    ERR_FAIL_COND_V_MSG(params.get_type() != Variant::STRING && params.get_type() != Variant::DICTIONARY,
                        PackedFloat32Array(), "Bark params must be JSON text or a Dictionary");
    const CharString json = variant_to_json(params).utf8();
    float *out = nullptr;
    int32_t n = 0;
    const int32_t status =
        tt_render_bark(bark_bank_->handle(), json.get_data(), static_cast<int32_t>(sample_rate), &out, &n);
    ERR_FAIL_COND_V_MSG(status != 0, PackedFloat32Array(),
                        String("tare.tools.tune: ") + String::utf8(tt_last_error()));
    PackedFloat32Array samples;
    samples.resize(n);
    std::memcpy(samples.ptrw(), out, static_cast<size_t>(n) * sizeof(float));
    tt_free(out);
    return samples;
}

Ref<AudioStreamWAV> TareSound::render_bark(const Variant &params, int64_t sample_rate) const {
    return samples_to_wav(render_bark_samples(params, sample_rate), sample_rate, false);
}

PackedFloat32Array TareSound::render_speech_natural_samples(const String &bank_name, const Variant &params,
                                                            int64_t sample_rate) const {
    ERR_FAIL_COND_V_MSG(!banks_.has(bank_name), PackedFloat32Array(),
                        String("Voice bank not loaded: ") + bank_name);
    const Ref<TareVoiceBank> bank = banks_[bank_name];
    ERR_FAIL_COND_V_MSG(bank.is_null() || !bank->has_plan(), PackedFloat32Array(),
                        String("Voice bank has no TVB2 plan index: ") + bank_name);
    ERR_FAIL_COND_V_MSG(params.get_type() != Variant::STRING && params.get_type() != Variant::DICTIONARY,
                        PackedFloat32Array(), "Speech params must be JSON text or a Dictionary");
    const CharString json = variant_to_json(params).utf8();
    float *out = nullptr;
    int32_t n = 0;
    const int32_t status =
        tt_render_speech_natural(bank->handle(), json.get_data(), static_cast<int32_t>(sample_rate), &out, &n);
    ERR_FAIL_COND_V_MSG(status != 0, PackedFloat32Array(),
                        String("tare.tools.tune: ") + String::utf8(tt_last_error()));
    PackedFloat32Array samples;
    samples.resize(n);
    std::memcpy(samples.ptrw(), out, static_cast<size_t>(n) * sizeof(float));
    tt_free(out);
    return samples;
}

Ref<AudioStreamWAV> TareSound::render_speech_natural(const String &bank_name, const Variant &params,
                                                     int64_t sample_rate) const {
    return samples_to_wav(render_speech_natural_samples(bank_name, params, sample_rate), sample_rate, false);
}

PackedFloat32Array TareSound::render_babble_natural_samples(const String &bank_name, const Variant &params,
                                                            int64_t sample_rate) const {
    ERR_FAIL_COND_V_MSG(!banks_.has(bank_name), PackedFloat32Array(),
                        String("Voice bank not loaded: ") + bank_name);
    const Ref<TareVoiceBank> bank = banks_[bank_name];
    ERR_FAIL_COND_V_MSG(bank.is_null() || !bank->has_plan(), PackedFloat32Array(),
                        String("Voice bank has no TVB2 plan index: ") + bank_name);
    ERR_FAIL_COND_V_MSG(params.get_type() != Variant::STRING && params.get_type() != Variant::DICTIONARY,
                        PackedFloat32Array(), "Babble params must be JSON text or a Dictionary");
    const CharString json = variant_to_json(params).utf8();
    float *out = nullptr;
    int32_t n = 0;
    const int32_t status =
        tt_render_babble_natural(bank->handle(), json.get_data(), static_cast<int32_t>(sample_rate), &out, &n);
    ERR_FAIL_COND_V_MSG(status != 0, PackedFloat32Array(),
                        String("tare.tools.tune: ") + String::utf8(tt_last_error()));
    PackedFloat32Array samples;
    samples.resize(n);
    std::memcpy(samples.ptrw(), out, static_cast<size_t>(n) * sizeof(float));
    tt_free(out);
    return samples;
}

Ref<AudioStreamWAV> TareSound::render_babble_natural(const String &bank_name, const Variant &params,
                                                     int64_t sample_rate) const {
    return samples_to_wav(render_babble_natural_samples(bank_name, params, sample_rate), sample_rate, false);
}

PackedFloat32Array TareSound::render_singing_samples(const String &bank_name, const Variant &params,
                                                     int64_t sample_rate) const {
    ERR_FAIL_COND_V_MSG(params.get_type() != Variant::STRING && params.get_type() != Variant::DICTIONARY,
                        PackedFloat32Array(), "Singing params must be JSON text or a Dictionary");
    const tt_bank *handle = nullptr;
    if (!bank_name.is_empty() && banks_.has(bank_name)) {
        const Ref<TareVoiceBank> bank = banks_[bank_name];
        if (bank.is_valid() && bank->has_plan()) handle = bank->handle();
    }
    const CharString json = variant_to_json(params).utf8();
    float *out = nullptr;
    int32_t n = 0;
    const int32_t status =
        tt_render_singing(handle, json.get_data(), static_cast<int32_t>(sample_rate), &out, &n);
    ERR_FAIL_COND_V_MSG(status != 0, PackedFloat32Array(),
                        String("tare.tools.tune: ") + String::utf8(tt_last_error()));
    PackedFloat32Array samples;
    samples.resize(n);
    std::memcpy(samples.ptrw(), out, static_cast<size_t>(n) * sizeof(float));
    tt_free(out);
    return samples;
}

Ref<AudioStreamWAV> TareSound::render_singing(const String &bank_name, const Variant &params,
                                              int64_t sample_rate) const {
    return samples_to_wav(render_singing_samples(bank_name, params, sample_rate), sample_rate, false);
}

// -- TareAmbientStream ---------------------------------------------------------------------------------------------

void TareAmbientStream::_bind_methods() {
    ClassDB::bind_method(D_METHOD("configure", "seed", "sample_rate"), &TareAmbientStream::configure, DEFVAL(48000));
    ClassDB::bind_method(D_METHOD("reset", "seed"), &TareAmbientStream::reset);
    ClassDB::bind_method(D_METHOD("set_params", "params"), &TareAmbientStream::set_params);
    ClassDB::bind_method(D_METHOD("render_frames", "n_frames"), &TareAmbientStream::render_frames);
    ClassDB::bind_method(D_METHOD("push_to_playback", "playback", "max_frames"),
                         &TareAmbientStream::push_to_playback, DEFVAL(1024));
    ClassDB::bind_method(D_METHOD("get_sample_rate"), &TareAmbientStream::get_sample_rate);
}

TareAmbientStream::~TareAmbientStream() { tt_ambient_free(stream_); }

Error TareAmbientStream::configure(int64_t seed, int64_t sample_rate) {
    tt_ambient *next = tt_ambient_new(static_cast<uint64_t>(seed), static_cast<int32_t>(sample_rate));
    ERR_FAIL_NULL_V_MSG(next, ERR_INVALID_PARAMETER, "Failed to create TareAmbientStream");
    tt_ambient_free(stream_);
    stream_ = next;
    sample_rate_ = static_cast<int32_t>(sample_rate);
    return OK;
}

void TareAmbientStream::reset(int64_t seed) {
    if (stream_) tt_ambient_reset(stream_, static_cast<uint64_t>(seed));
}

Error TareAmbientStream::set_params(const Variant &params) {
    ERR_FAIL_NULL_V_MSG(stream_, ERR_UNCONFIGURED, "Call configure() before set_params()");
    ERR_FAIL_COND_V_MSG(params.get_type() != Variant::STRING && params.get_type() != Variant::DICTIONARY,
                        ERR_INVALID_PARAMETER, "Ambient params must be JSON text or a Dictionary");
    const CharString json = variant_to_json(params).utf8();
    return tt_ambient_set_params(stream_, json.get_data()) == 0 ? OK : ERR_INVALID_PARAMETER;
}

PackedVector2Array TareAmbientStream::render_frames(int64_t n_frames) {
    ERR_FAIL_NULL_V_MSG(stream_, PackedVector2Array(), "Call configure() before render_frames()");
    if (n_frames <= 0) return PackedVector2Array();
    const size_t n = static_cast<size_t>(n_frames);
    if (scratch_.size() < n * 2) scratch_.resize(n * 2);
    if (tt_ambient_render_block(stream_, scratch_.data(), static_cast<int32_t>(n)) != 0) return PackedVector2Array();
    PackedVector2Array out;
    out.resize(static_cast<int64_t>(n));
    Vector2 *w = out.ptrw();
    for (size_t i = 0; i < n; ++i) w[i] = Vector2(scratch_[2 * i], scratch_[2 * i + 1]);
    return out;
}

int64_t TareAmbientStream::push_to_playback(const Ref<AudioStreamGeneratorPlayback> &playback, int64_t max_frames) {
    if (!stream_ || playback.is_null() || max_frames <= 0) return 0;
    const int64_t avail = playback->get_frames_available();
    const int64_t n = std::min(avail, max_frames);
    if (n <= 0) return 0;
    if (scratch_.size() < static_cast<size_t>(n * 2)) scratch_.resize(static_cast<size_t>(n * 2));
    if (tt_ambient_render_block(stream_, scratch_.data(), static_cast<int32_t>(n)) != 0) return 0;
    if (frame_buf_.size() != n) frame_buf_.resize(n);
    Vector2 *w = frame_buf_.ptrw();
    for (int64_t i = 0; i < n; ++i) w[i] = Vector2(scratch_[2 * i], scratch_[2 * i + 1]);
    return playback->push_buffer(frame_buf_) ? n : 0;
}

// -- TareBardStream ------------------------------------------------------------------------------------------------

void TareBardStream::_bind_methods() {
    ClassDB::bind_method(D_METHOD("configure_stream", "seed", "sample_rate"), &TareBardStream::configure_stream,
                         DEFVAL(48000));
    ClassDB::bind_method(D_METHOD("reset", "seed"), &TareBardStream::reset);
    ClassDB::bind_method(D_METHOD("set_params", "params"), &TareBardStream::set_params);
    ClassDB::bind_method(D_METHOD("render_frames", "n_frames"), &TareBardStream::render_frames);
    ClassDB::bind_method(D_METHOD("push_to_playback", "playback", "max_frames"), &TareBardStream::push_to_playback,
                         DEFVAL(1024));
    ClassDB::bind_method(D_METHOD("get_sample_rate"), &TareBardStream::get_sample_rate);
}

TareBardStream::~TareBardStream() { tt_bard_free(stream_); }

Error TareBardStream::configure_stream(int64_t seed, int64_t sample_rate) {
    tt_bard *next = tt_bard_new(static_cast<uint64_t>(seed), static_cast<int32_t>(sample_rate));
    ERR_FAIL_NULL_V_MSG(next, ERR_INVALID_PARAMETER, "Failed to create TareBardStream");
    tt_bard_free(stream_);
    stream_ = next;
    sample_rate_ = static_cast<int32_t>(sample_rate);
    return OK;
}

void TareBardStream::reset(int64_t seed) {
    if (stream_) tt_bard_reset(stream_, static_cast<uint64_t>(seed));
}

Error TareBardStream::set_params(const Variant &params) {
    ERR_FAIL_NULL_V_MSG(stream_, ERR_UNCONFIGURED, "Call configure_stream() before set_params()");
    ERR_FAIL_COND_V_MSG(params.get_type() != Variant::STRING && params.get_type() != Variant::DICTIONARY,
                        ERR_INVALID_PARAMETER, "Bard params must be JSON text or a Dictionary");
    const CharString json = variant_to_json(params).utf8();
    return tt_bard_configure(stream_, json.get_data()) == 0 ? OK : ERR_INVALID_PARAMETER;
}

PackedVector2Array TareBardStream::render_frames(int64_t n_frames) {
    ERR_FAIL_NULL_V_MSG(stream_, PackedVector2Array(), "Call configure_stream() before render_frames()");
    if (n_frames <= 0) return PackedVector2Array();
    const size_t n = static_cast<size_t>(n_frames);
    if (scratch_.size() < n * 2) scratch_.resize(n * 2);
    if (tt_bard_render_block(stream_, scratch_.data(), static_cast<int32_t>(n)) != 0) return PackedVector2Array();
    PackedVector2Array out;
    out.resize(static_cast<int64_t>(n));
    Vector2 *w = out.ptrw();
    for (size_t i = 0; i < n; ++i) w[i] = Vector2(scratch_[2 * i], scratch_[2 * i + 1]);
    return out;
}

int64_t TareBardStream::push_to_playback(const Ref<AudioStreamGeneratorPlayback> &playback, int64_t max_frames) {
    if (!stream_ || playback.is_null() || max_frames <= 0) return 0;
    const int64_t avail = playback->get_frames_available();
    const int64_t n = std::min(avail, max_frames);
    if (n <= 0) return 0;
    if (scratch_.size() < static_cast<size_t>(n * 2)) scratch_.resize(static_cast<size_t>(n * 2));
    if (tt_bard_render_block(stream_, scratch_.data(), static_cast<int32_t>(n)) != 0) return 0;
    if (frame_buf_.size() != n) frame_buf_.resize(n);
    Vector2 *w = frame_buf_.ptrw();
    for (int64_t i = 0; i < n; ++i) w[i] = Vector2(scratch_[2 * i], scratch_[2 * i + 1]);
    return playback->push_buffer(frame_buf_) ? n : 0;
}

}  // namespace godot
