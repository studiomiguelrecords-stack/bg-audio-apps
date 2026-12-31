#include "VoiceCheck.h"

#include "../Modules/Cleanup.h"
#include "../Modules/DeEsser.h"
#include "../Modules/Stages.h"
#include "PluginProcessor.h"

namespace bgvl
{
namespace
{
    constexpr double kMemory = 40.0;    ///< Seconds of recording.
    constexpr double kStopped = 1.5;    ///< Seconds of silence while the song stands still. Many sing with it standing still.
    constexpr double kPatience = 30.0;  ///< Seconds without a voice.

    double now() { return 0.001 * juce::Time::getMillisecondCounterHiRes(); }
    juce::String hz (float f) { return f >= 1000.0f ? juce::String (f * 0.001f, 1) + " kHz" : juce::String (juce::roundToInt (f)) + " Hz"; }
    juce::String db (float d) { return (d > 0.0f ? "+" : "") + juce::String (d, 1) + " dB"; }

    juce::String nameOf (float f)
    {
        return f < 260.0f ? "Muddy" : f < 520.0f ? "Boxy" : f < 1300.0f ? "Honky" : "Nasal";
    }
}

VoiceCheck::VoiceCheck (PluginProcessor& p) : processor (p) {}

float VoiceCheck::progress() const { return static_cast<float> (std::clamp (recorder.seconds() / kEnough, 0.0, 1.0)); }

void VoiceCheck::start (bool applyWhenDone)
{
    job.cancel();
    ready = false;
    applies = applyWhenDone;
    waits = false;
    lastSeconds = 0.0;
    lastSound = bgvl::now();
    recorder.start (processor.getSampleRate() > 0.0 ? processor.getSampleRate() : 44100.0, kMemory);
    state = State::listening;
    says = "Sing, or play the vocal.";
}

void VoiceCheck::cancel()
{
    if (! isBusy()) return;
    recorder.take();
    job.cancel();
    ready = false;
    state = found.empty() ? State::idle : State::done;
    says.clear();
}

void VoiceCheck::finish()
{
    if (state != State::listening) return;
    state = State::thinking;
    says = "Looking at the voice...";
    const double rate = recorder.sampleRate();
    job.run ([this, rate, audio = recorder.take()] (const std::atomic<bool>&)
    {
        report = voice::analyse (audio, rate);
        ready = true;
    });
}

void VoiceCheck::update()
{
    if (state == State::listening)
    {
        const double heard = recorder.seconds();
        if (heard > lastSeconds) { lastSeconds = heard; lastSound = bgvl::now(); }
        if (! applies) return; // Mix it all says when.
        if (heard >= kEnough || (heard >= kLeast && ! processor.isSongPlaying() && bgvl::now() - lastSound > kStopped)) finish();
        else if (bgvl::now() - lastSound > kPatience)
        {
            if (heard >= kLeast) { finish(); return; }
            recorder.take();
            state = State::failed;
            says = "No voice was heard. Is the song playing?";
        }
    }
    if (state == State::thinking && ready.exchange (false))
    {
        waits = true;
        state = State::done;
        if (applies) apply (true);
    }
}

int VoiceCheck::apply (bool withLevel)
{
    if (! std::exchange (waits, false)) return 0;
    if (! report.heard)
    {
        state = State::failed;
        if (! applies) { state = State::idle; says.clear(); return 0; }
        says = "That was too little voice to judge. Sing a few lines.";
        return 0;
    }
    const PluginProcessor::Edit edit (processor, "Voice Check");
    takeBack(); // What was heard is the voice without the last corrections.

    auto& modules = processor.modules();
    auto& trim = processor.parameter (modules.inputIndex(), InputStage::trim);
    float trimmed = trim.natural();
    if (withLevel)
    {
        const float wanted = trim.spec().clamp (kTargetDb - report.peakDb);
        if (std::abs (wanted - trimmed) >= 0.75f)
        {
            found.push_back ({ Kind::level, "Level", "Trim " + db (wanted) + ", so the loud words land where the styles expect them.", { { &trim, trimmed, wanted } }, 0.0f, {} });
            trimmed = wanted;
        }
    }
    int fix = 0;
    for (const auto& b : report.bumps)
    {
        const auto at = [&] (int offset) { return &processor.voiceParameter (VoiceFit::freqParam (fix) + offset); };
        found.push_back ({ Kind::tone, nameOf (b.freq), hz (b.freq) + " sticks out by " + juce::String (b.over, 1) + " dB. Turned down by " + juce::String (-b.gain, 1) + " dB.",
                           { { at (0), at (0)->spec().def, b.freq }, { at (1), 0.0f, b.gain }, { at (2), at (2)->spec().def, b.q } }, 0.0f, {} });
        ++fix;
    }
    if (report.smooth > 0.0f)
        found.push_back ({ Kind::harsh, "Harsh", hz (report.harshFreq) + " sticks out by " + juce::String (report.harshOver, 1) + " dB. Smooth holds it back only while it does.",
                           { { &processor.voiceParameter (VoiceFit::smooth), 0.0f, juce::roundToInt (report.smooth / 5.0f) * 5.0f } }, 0.0f, {} });

    const auto had = [&] (ModuleType type, int parameter)
    {
        std::vector<std::pair<int, float>> old;
        for (int i = 0; i < modules.size(); ++i) if (modules[i].info().type == type) old.emplace_back (i, processor.parameter (i, parameter).natural());
        return old;
    };
    if (report.essFreq)
    {
        const float f = std::clamp (*report.essFreq, 4000.0f, 9000.0f);
        found.push_back ({ Kind::ess, "Your \"s\"", "Begins near " + hz (*report.essFreq) + ". The de-esser works from " + hz (f) + " in every style.", {}, f, had (ModuleType::deEsser, DeEsser::freq) });
    }
    if (report.noiseDb)
        if (const float threshold = *report.noiseDb + trimmed + 10.0f; threshold > -50.0f)
        {
            const float t = std::min (threshold, -38.0f);
            found.push_back ({ Kind::noise, "Noisy room", "The pauses are at " + juce::String (juce::roundToInt (*report.noiseDb + trimmed)) + " dB. Cleanup closes at " + juce::String (juce::roundToInt (t)) + " dB in every style.", {}, t, had (ModuleType::cleanup, Cleanup::threshold) });
        }
    for (const auto& i : found) set (i, true);
    auto profile = processor.voiceProfile();
    profile.checked = true;
    processor.setVoiceProfile (profile);

    state = State::done;
    const bool tone = std::any_of (found.begin(), found.end(), [] (const auto& i) { return i.kind == Kind::tone || i.kind == Kind::harsh; });
    says = tone ? juce::String ("Fitted to this voice.") : report.toneHeard ? juce::String ("The tone of this voice needs no fixing.") : juce::String ("Too few notes to judge the tone. The rest is set.");
    return static_cast<int> (found.size());
}

void VoiceCheck::set (const Item& item, bool on)
{
    if (item.kind == Kind::ess || item.kind == Kind::noise)
    {
        auto p = processor.voiceProfile();
        (item.kind == Kind::ess ? p.essFreq : p.gate) = on ? std::optional (item.value) : std::nullopt;
        processor.setVoiceProfile (p, item.old);
        return;
    }
    for (const auto& s : item.sets)
    {
        const float v = s.parameter->spec().clamp (on ? s.after : s.before);
        if (juce::exactlyEqual (s.parameter->natural(), v)) continue;
        s.parameter->beginChangeGesture();
        s.parameter->setNatural (v);
        s.parameter->endChangeGesture();
    }
}

bool VoiceCheck::isOn (std::size_t n) const
{
    const auto& item = found[n];
    if (item.kind == Kind::ess)   return processor.voiceProfile().essFreq == item.value;
    if (item.kind == Kind::noise) return processor.voiceProfile().gate == item.value;
    return std::all_of (item.sets.begin(), item.sets.end(), [] (const auto& s) { return std::abs (s.parameter->natural() - s.parameter->spec().clamp (s.after)) < 1.0e-3f * std::max (1.0f, std::abs (s.after)); });
}

void VoiceCheck::setOn (std::size_t n, bool on)
{
    if (n >= found.size() || isOn (n) == on) return;
    const PluginProcessor::Edit edit (processor, "Voice Check: " + found[n].title);
    set (found[n], on);
}

void VoiceCheck::takeBack()
{
    for (std::size_t i = 0; i < found.size(); ++i) if (isOn (i)) set (found[i], false);
    found.clear();
    // Also what an earlier visit to the project left behind.
    for (int p = VoiceFit::freq1; p < VoiceFit::numParams; ++p)
        if (auto& q = processor.voiceParameter (p); ! juce::exactlyEqual (q.natural(), q.spec().def)) { q.beginChangeGesture(); q.setNatural (q.spec().def); q.endChangeGesture(); }
    processor.setVoiceProfile ({});
    if (state == State::done) state = State::idle;
    says.clear();
}

} // namespace bgvl
