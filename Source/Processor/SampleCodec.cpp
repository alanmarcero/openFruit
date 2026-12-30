#include "SampleCodec.h"

#include <juce_audio_formats/juce_audio_formats.h>

#include <algorithm>
#include <cmath>
#include <cstdint>
#include <map>

namespace openfruit::plugin {
namespace {

constexpr int kMaxEncodedFlacChars = 64 * 1024 * 1024;
constexpr size_t kMaxFlacBytes = 48u * 1024u * 1024u;
constexpr int kMaxSampleChannels = 8;
constexpr juce::int64 kMaxSampleFrames = 384000 * 60;
constexpr juce::int64 kMaxTotalSamples = 32 * 1024 * 1024;

// Redacts absolute directories from persisted session labels while preserving relative paths.
juce::String safeSampleLabel(const std::string& path, const std::string& fallbackName) {
    if (path.empty())
        return juce::String(fallbackName);
    const juce::String raw(path);
    const bool isWindowsDrive = raw.length() >= 3 && raw[1] == ':' && (raw[2] == '\\' || raw[2] == '/');
    const bool isAbsolute = juce::File::isAbsolutePath(raw) || raw.startsWithChar('/') || isWindowsDrive;
    if (!isAbsolute)
        return raw;
    const int lastSep = std::max(raw.lastIndexOfChar('/'), raw.lastIndexOfChar('\\'));
    if (lastSep >= 0)
        return raw.substring(lastSep + 1);
    return raw;
}

juce::String computeContentKey(const engine::SampleData& sample) {
    uint64_t hash = 1469598103934665603ULL;
    const auto mix = [&hash](const void* data, size_t size) {
        const auto* bytes = static_cast<const unsigned char*>(data);
        for (size_t i = 0; i < size; ++i) {
            hash ^= bytes[i];
            hash *= 1099511628211ULL;
        }
    };
    const double sampleRate = sample.sampleRate;
    const int numChannels = sample.numChannels();
    const int64_t numFrames = sample.numFrames();
    mix(&sampleRate, sizeof(sampleRate));
    mix(&numChannels, sizeof(numChannels));
    mix(&numFrames, sizeof(numFrames));
    for (const auto& channel : sample.channels) {
        if (!channel.empty())
            mix(channel.data(), channel.size() * sizeof(float));
    }
    return juce::String::toHexString(static_cast<juce::int64>(hash));
}

} // namespace

juce::ValueTree makeSampleFiles(const engine::Engine& engine, SampleEncodeCache& cache) {
    juce::ValueTree files { "SampleFiles" };
    std::map<juce::String, int> blobForKey;
    int nextBlob = 0;

    std::lock_guard<std::mutex> lock(cache.mutex);
    std::erase_if(cache.entries, [](const SampleEncodeCache::Entry& entry) { return entry.owner.expired(); });

    for (int track = 0; track < engine::kMaxTracks; ++track) {
        const auto sample = engine.sample(track);
        if (sample == nullptr || !sample->isLoaded || sample->numFrames() <= 0 || sample->channels.empty()
            || sample->isFactory() || sample->sourceLabel.empty()) {
            continue;
        }

        files.setProperty("track" + juce::String(track), safeSampleLabel(sample->sourceLabel, sample->name), nullptr);

        juce::String key;
        juce::String base64;

        const auto ptrHit = std::ranges::find_if(cache.entries, [&sample](const SampleEncodeCache::Entry& entry) {
            return entry.owner.lock().get() == sample.get();
        });
        if (ptrHit != cache.entries.end()) {
            key = ptrHit->contentKey;
            base64 = ptrHit->base64Flac;
        }

        if (key.isEmpty()) {
            key = computeContentKey(*sample);
            if (ptrHit != cache.entries.end())
                ptrHit->contentKey = key;
        }

        if (base64.isEmpty()) {
            const auto keyHit = std::ranges::find_if(cache.entries, [&key](const SampleEncodeCache::Entry& entry) {
                return entry.contentKey == key && entry.base64Flac.isNotEmpty();
            });
            if (keyHit != cache.entries.end()) {
                base64 = keyHit->base64Flac;
                cache.entries.push_back({ sample, key, base64 });
            }
        }

        if (base64.isEmpty()) {
            const int channels = std::min(sample->numChannels(), static_cast<int>(sample->channels.size()));
            const int frames = static_cast<int>(std::min<int64_t>(sample->numFrames(), 0x7fffffff));
            if (channels <= 0 || frames <= 0)
                continue;

            juce::AudioBuffer<float> buffer(channels, frames);
            buffer.clear();
            for (int ch = 0; ch < channels; ++ch) {
                const auto& source = sample->channels[static_cast<size_t>(ch)];
                const int count = std::min(frames, static_cast<int>(source.size()));
                if (count > 0)
                    buffer.copyFrom(ch, 0, source.data(), count);
            }

            juce::MemoryBlock encoded;
            auto stream = std::unique_ptr<juce::OutputStream>(new juce::MemoryOutputStream(encoded, false));
            juce::FlacAudioFormat flac;
            const double rate = sample->sampleRate > 0.0 ? sample->sampleRate : 44100.0;
            const auto options = juce::AudioFormatWriterOptions{}
                .withSampleRate(rate)
                .withNumChannels(channels)
                .withBitsPerSample(24);
            auto writer = flac.createWriterFor(stream, options);
            if (writer == nullptr || !writer->writeFromAudioSampleBuffer(buffer, 0, frames))
                continue;
            writer.reset();

            if (encoded.getSize() == 0)
                continue;
            base64 = juce::Base64::toBase64(encoded.getData(), encoded.getSize());
            cache.entries.push_back({ sample, key, base64 });
        }

        auto found = blobForKey.find(key);
        if (found == blobForKey.end()) {
            const int blobId = nextBlob++;
            juce::ValueTree blob { "Blob" };
            blob.setProperty("id", blobId, nullptr);
            blob.setProperty("codec", "flac", nullptr);
            blob.setProperty("data", base64, nullptr);
            files.addChild(blob, -1, nullptr);
            found = blobForKey.emplace(key, blobId).first;
        }

        juce::ValueTree use { "Use" };
        use.setProperty("track", track, nullptr);
        use.setProperty("blob", found->second, nullptr);
        use.setProperty("name", juce::String(sample->name), nullptr);
        if (std::isfinite(sample->detectedBpm) && sample->detectedBpm >= 40.0 && sample->detectedBpm <= 240.0)
            use.setProperty("bpm", sample->detectedBpm, nullptr);
        files.addChild(use, -1, nullptr);
    }

    return files;
}

void restoreSampleFiles(const juce::ValueTree& files, engine::Engine& engine, SampleEncodeCache& cache) {
    if (!files.isValid())
        return;

    std::map<int, juce::MemoryBlock> blobs;
    for (int i = 0; i < files.getNumChildren(); ++i) {
        const auto child = files.getChild(i);
        if (!child.hasType("Blob"))
            continue;
        const auto text = child.getProperty("data").toString();
        if (text.isEmpty() || text.length() > kMaxEncodedFlacChars)
            continue;

        juce::MemoryBlock encoded;
        juce::MemoryOutputStream stream(encoded, false);
        juce::Base64::convertFromBase64(stream, text);
        if (encoded.getSize() > 0 && encoded.getSize() <= kMaxFlacBytes)
            blobs[static_cast<int>(child.getProperty("id", -1))] = std::move(encoded);
    }

    std::array<bool, engine::kMaxTracks> embedded {};
    juce::FlacAudioFormat flac;

    for (int i = 0; i < files.getNumChildren(); ++i) {
        const auto child = files.getChild(i);
        if (!child.hasType("Use"))
            continue;
        const int track = child.getProperty("track", -1);
        const int blobId = child.getProperty("blob", -1);
        if (track < 0 || track >= engine::kMaxTracks)
            continue;
        const auto blob = blobs.find(blobId);
        if (blob == blobs.end())
            continue;

        std::unique_ptr<juce::AudioFormatReader> reader(flac.createReaderFor(
            new juce::MemoryInputStream(blob->second.getData(), blob->second.getSize(), false), true));
        if (reader == nullptr || reader->numChannels <= 0 || reader->numChannels > kMaxSampleChannels
            || reader->sampleRate < 8000.0 || reader->sampleRate > 384000.0
            || reader->lengthInSamples <= 0 || reader->lengthInSamples > kMaxSampleFrames
            || static_cast<juce::int64>(reader->numChannels) * reader->lengthInSamples > kMaxTotalSamples) {
            continue;
        }

        const int channels = static_cast<int>(reader->numChannels);
        const int frames = static_cast<int>(reader->lengthInSamples);
        juce::AudioBuffer<float> buffer(channels, frames);
        if (!reader->read(&buffer, 0, frames, 0, true, true))
            continue;

        std::vector<std::vector<float>> channelData(static_cast<size_t>(channels));
        for (int ch = 0; ch < channels; ++ch) {
            const float* ptr = buffer.getReadPointer(ch);
            channelData[static_cast<size_t>(ch)].assign(ptr, ptr + frames);
        }

        const auto path = files.getProperty("track" + juce::String(track)).toString().toStdString();
        const auto name = child.getProperty("name").toString().toStdString();
        const auto label = safeSampleLabel(path, name);
        auto sampleName = juce::File::createFileWithoutCheckingPath(label).getFileNameWithoutExtension();
        if (!name.empty())
            sampleName = juce::String(name);

        const double savedBpm = static_cast<double>(child.getProperty("bpm", 0.0));
        auto sample = engine::makeSample(sampleName.toStdString(), label.toStdString(),
                                         reader->sampleRate, std::move(channelData), nullptr, savedBpm);
        if (sample == nullptr)
            continue;

        const auto key = computeContentKey(*sample);
        const auto base64 = juce::Base64::toBase64(blob->second.getData(), blob->second.getSize());
        {
            std::lock_guard<std::mutex> lock(cache.mutex);
            cache.entries.push_back({ sample, key, base64 });
        }
        engine.setSample(track, std::move(sample));
        embedded[static_cast<size_t>(track)] = true;
    }

    // Path-only sessions never read the local filesystem; install unloaded placeholders instead.
    for (int track = 0; track < engine::kMaxTracks; ++track) {
        if (embedded[static_cast<size_t>(track)])
            continue;
        const auto path = files.getProperty("track" + juce::String(track)).toString();
        if (path.isEmpty())
            continue;
        const auto label = safeSampleLabel(path.toStdString(), {});
        engine.setSample(track, engine::makeMissingSample(label.toStdString()));
    }
}

} // namespace openfruit::plugin
