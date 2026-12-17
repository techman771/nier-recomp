// Frame captures: one frame's renderer commands saved to a file, and a mode that renders such a
// file over and over without the game (framecapture.cpp). For graphics bugs: the scene is exact,
// starts in seconds and is the same every run.
#pragma once
#include <cstdint>
#include <functional>
#include <string>
#include <vector>
#include "renderer.h"

// Writes the frame (shaders with their microcode, textures, draws, resolves) to `path`.
// `microcode` returns a shader's words by stage and hash, or null.
void FrameCaptureSave(const RendererFrame& frame, const std::string& path,
                      const std::function<const std::vector<uint32_t>*(bool pixel, uint64_t hash)>& microcode);

// Recordings: every frame over `seconds` in one file (see framecapture.cpp). Start, then add each
// frame as it is submitted; the recording ends itself. GPU emulation thread only.
void FrameSequenceStart(const std::string& path, double seconds, const std::function<const std::vector<uint32_t>*(bool pixel, uint64_t hash)>& microcode);
bool FrameSequenceActive();
void FrameSequenceAdd(const RendererFrame& frame);

// After a capture is saved: deletes the oldest ones above NIER_CAPTURE_MAX_GB (default 10, 0 = no
// limit), except those named in keep.txt in that folder (capturelimit.cpp). `path` is the new capture.
void CaptureTrimLater(const std::string& path);
int CaptureTrim(const std::string& folder, double maxBytes, const std::string& justSaved);   // how many went

// NIER_REPLAY_FRAME=<file>: renders that capture or recording instead of running the game; never returns then.
// Call once the presenter has been started.
void FrameReplayRunIfRequested();
