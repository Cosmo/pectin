#pragma once

namespace pectin::cam::video {

/* Offers every detected camera with a video mode to macOS. Called once, after both ports have been probed. */
void publish() noexcept;

}  // namespace pectin::cam::video
