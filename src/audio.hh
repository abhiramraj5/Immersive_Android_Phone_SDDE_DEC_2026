#pragma once

#include "library.hh"

#include <atomic>
#include <cstdint>
#include <string>

namespace pmp
{
	struct PlaybackSnapshot
	{
		bool hasTrack = false;
		bool isPlaying = false;
		bool pausedByUser = false;
		bool pausedByGame = false;
		bool finishedNaturally = false;
		double positionSec = 0.0;
		double durationSec = 0.0;
		TrackInfo currentTrack;
		uint64_t trackChangeCounter = 0;
	};

	class AudioEngine
	{
	public:
		AudioEngine();
		~AudioEngine();

		bool Init();
		void Shutdown();
		void PrepareProcessTermination();

		bool PlayTrack(const TrackInfo& track);
		void Stop();
		void SetUserPaused(bool paused);
		void ToggleUserPaused();
		void SetGamePaused(bool paused);
		void SeekSeconds(double seconds);

		void SetUserVolume(float linear01);
		void SetDucking(bool duck, float duckScale01);

		PlaybackSnapshot GetSnapshot();
		bool ConsumeNaturalFinish();

		// Offline decoder smoke test helper: decodes up to maxFrames stereo f32 frames from a file.
		static bool TestDecodeFileHead(const TrackInfo& track, uint32_t maxFrames = 4096);

	private:
		struct Impl;
		Impl* m = nullptr;
	};
}
