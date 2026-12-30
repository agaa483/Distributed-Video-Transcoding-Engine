#include "media/video_transcoder.hpp"

#include "media/ffmpeg_command.hpp"

#include <string>
#include <utility>
#include <vector>

namespace transcoder {

void transcode(const std::filesystem::path& input, const std::filesystem::path& output,
               const TranscodeOptions& options) {
    require_different_files(input, output);

    // "0:a?" means all audio from input 0; the ? makes it optional.
    std::vector<std::string> args{"-i", file_argument(input),
                                  "-map", "0:V:0", "-map", "0:a?",
                                  "-c:v", options.video_codec,
                                  "-crf", std::to_string(options.crf),
                                  "-preset", options.preset,
                                  "-c:a", "copy"};
    if (options.quality) {
        // scale=width:height. If the video is wider than tall, set the height,
        // otherwise the width. -2 means "keep the shape, rounded to an even number".
        const std::string size = std::to_string(*options.quality);
        args.insert(args.end(), {"-vf", "scale='if(gt(iw,ih),-2," + size +
                                            ")':'if(gt(iw,ih)," + size + ",-2)'"});
    }
    run_ffmpeg_to_file(std::move(args), output);
}

}  // namespace transcoder
