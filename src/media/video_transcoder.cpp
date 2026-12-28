#include "media/video_transcoder.hpp"

#include "media/ffmpeg_command.hpp"

namespace transcoder {

void transcode(const std::filesystem::path& input, const std::filesystem::path& output,
               const TranscodeOptions& options) {
    require_different_files(input, output);

    // "0:a?" means all audio from input 0; the ? makes it optional.
    run_ffmpeg_to_file({"-i", file_argument(input),
                        "-map", "0:V:0", "-map", "0:a?",
                        "-c:v", options.video_codec,
                        "-crf", std::to_string(options.crf),
                        "-preset", options.preset,
                        "-c:a", "copy"},
                       output);
}

}  // namespace transcoder
