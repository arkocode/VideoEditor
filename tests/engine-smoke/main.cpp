#include <Mlt.h>

#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <filesystem>
#include <iostream>
#include <stdexcept>
#include <thread>

namespace {

constexpr int width = 320;
constexpr int height = 180;
constexpr int cutFrame = 24;
constexpr int frameCount = 48;

struct MltRuntime
{
    MltRuntime()
    {
        if (!mlt_factory_init(nullptr))
            throw std::runtime_error("Could not initialize the MLT plugin repository.");
    }

    ~MltRuntime() { mlt_factory_close(); }
};

void require(bool condition, const char* message)
{
    if (!condition)
        throw std::runtime_error(message);
}

void checkFrame(Mlt::Playlist& timeline, int position, bool red)
{
    require(timeline.seek(position) == 0, "The playlist could not seek.");
    mlt_frame handle = nullptr;
    const int result = mlt_service_get_frame(timeline.get_service(), &handle, 0);
    Mlt::Frame frame(handle);
    mlt_frame_close(handle);
    require(result == 0 && frame.is_valid(), "The playlist returned no frame.");

    auto pixelFormat = mlt_image_rgba;
    int imageWidth = width;
    int imageHeight = height;
    const auto* image = frame.get_image(pixelFormat, imageWidth, imageHeight);
    require(image && pixelFormat == mlt_image_rgba && imageWidth > 0 && imageHeight > 0,
            "The playlist returned no RGBA image.");
    const auto* pixel = image + (static_cast<std::size_t>(imageHeight / 2) * imageWidth + imageWidth / 2) * 4;
    require(red ? pixel[0] > 180 && pixel[2] < 75 : pixel[2] > 180 && pixel[0] < 75,
            "The decoded image is from the wrong side of the cut.");

    auto audioFormat = mlt_audio_s16;
    int frequency = 48'000;
    int channels = 1;
    int samples = 1'920;
    const auto* audio = static_cast<const std::int16_t*>(frame.get_audio(audioFormat, frequency, channels, samples));
    require(audio && audioFormat == mlt_audio_s16 && channels >= 1 && samples > 1,
            "The playlist returned no PCM audio.");
    int crossings = 0;
    for (int sample = 1; sample < samples; ++sample) {
        if (audio[(sample - 1) * channels] <= 0 && audio[sample * channels] > 0)
            ++crossings;
    }
    const double toneFrequency = static_cast<double>(crossings) * frequency / samples;
    require(std::abs(toneFrequency - (red ? 440.0 : 880.0)) < 80.0,
            "The decoded audio is from the wrong side of the cut.");
}

struct PlaybackFrames
{
    std::atomic<bool> beforeCut = false;
    std::atomic<bool> afterCut = false;
};

void frameShown(mlt_properties, void* userData, mlt_event_data event)
{
    auto& frames = *static_cast<PlaybackFrames*>(userData);
    const auto frame = mlt_event_data_to_frame(event);
    if (!frame)
        return;

    const auto position = mlt_frame_get_position(frame);
    if (position == cutFrame - 1)
        frames.beforeCut = true;
    if (position == cutFrame)
        frames.afterCut = true;
}

void playAcrossCut(Mlt::Profile& profile, Mlt::Playlist& timeline)
{
    PlaybackFrames frames;
    Mlt::Consumer playback(profile, "sdl2_audio");
    require(playback.is_valid(), "The SDL audio consumer is unavailable.");
    require(mlt_events_listen(playback.get_properties(), &frames, "consumer-frame-show", frameShown) != nullptr,
            "Could not listen to preview frames.");
    playback.set("real_time", -1);
    playback.set("terminate_on_pause", 1);
    require(playback.connect(timeline) == 0, "Could not connect preview playback.");
    timeline.seek(0);
    timeline.set_speed(1.0);
    require(playback.start() == 0, "Could not start preview playback.");
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(10);
    while (!(frames.beforeCut && frames.afterCut) && !playback.is_stopped()
           && std::chrono::steady_clock::now() < deadline) {
        std::this_thread::sleep_for(std::chrono::milliseconds(10));
    }
    playback.stop();
    require(frames.beforeCut && frames.afterCut, "Preview playback did not present the two frames at the cut.");
}

void exportTimeline(Mlt::Profile& profile, Mlt::Playlist& timeline, const char* output)
{
    require(!std::filesystem::exists(output), "The export path already exists.");
    Mlt::Consumer exporter(profile, "avformat", output);
    require(exporter.is_valid(), "The FFmpeg export consumer is unavailable.");
    exporter.set("f", "mp4");
    exporter.set("vcodec", "mpeg4");
    exporter.set("acodec", "aac");
    exporter.set("real_time", -1);
    exporter.set("terminate_on_pause", 1);
    require(exporter.connect(timeline) == 0, "Could not connect the export consumer.");
    timeline.seek(0);
    timeline.set_speed(1.0);
    require(exporter.start() == 0, "Could not start export.");
    const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(15);
    while (!exporter.is_stopped() && std::chrono::steady_clock::now() < deadline)
        std::this_thread::sleep_for(std::chrono::milliseconds(10));
    const bool completed = exporter.is_stopped();
    exporter.stop();
    require(completed && std::filesystem::exists(output) && std::filesystem::file_size(output) > 0,
            "Export did not produce a file.");
    Mlt::Producer exported(profile, "avformat", output);
    require(exported.is_valid() && exported.get_length() == frameCount,
            "The exported file could not be reopened at the expected length.");
}

} // namespace

int main(int argc, char** argv)
{
    if (argc != 4) {
        std::cerr << "Usage: VideoEditorEngineSmoke red-440hz.mp4 blue-880hz.mp4 output.mp4\n";
        return 2;
    }

    try {
        MltRuntime runtime;
        Mlt::Profile profile;
        profile.set_frame_rate(25, 1);
        profile.set_width(width);
        profile.set_height(height);
        profile.set_progressive(1);
        profile.set_sample_aspect(1, 1);
        profile.set_display_aspect(16, 9);
        profile.set_explicit(1);

        const std::string firstPath = std::string("avformat:") + argv[1];
        const std::string secondPath = std::string("avformat:") + argv[2];
        Mlt::Producer first(profile, "loader", firstPath.c_str());
        Mlt::Producer second(profile, "loader", secondPath.c_str());
        require(first.is_valid() && second.is_valid(), "Could not open both test clips.");
        Mlt::Playlist timeline(profile);
        require(timeline.append(first, 12, 35) == 0 && timeline.append(second, 4, 27) == 0,
                "Could not append the trimmed clips.");
        require(timeline.get_playtime() == frameCount, "The trimmed timeline has the wrong duration.");

        timeline.pause();
        checkFrame(timeline, cutFrame - 1, true);
        checkFrame(timeline, cutFrame, false);
        checkFrame(timeline, cutFrame - 1, true);
        std::cout << "Paused seeks switched both image and audio at the cut.\n";
        playAcrossCut(profile, timeline);
        std::cout << "Preview playback presented both frames at the cut.\n";
        exportTimeline(profile, timeline, argv[3]);
        std::cout << "The MP4 reopened with all 48 frames.\n";
    } catch (const std::exception& error) {
        std::cerr << error.what() << '\n';
        return 1;
    }
}
