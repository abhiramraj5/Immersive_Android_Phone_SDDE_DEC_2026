#include "audio.hh"
#include "log.hh"

#include <Windows.h>
#include <mfapi.h>
#include <mfidl.h>
#include <mfreadwrite.h>

#include <algorithm>
#include <atomic>
#include <cmath>
#include <condition_variable>
#include <cstring>
#include <mutex>
#include <thread>
#include <vector>

#include "dr_mp3.h"
#include "dr_flac.h"
#include "dr_wav.h"
#define MA_NO_DECODING
#define MA_NO_ENCODING
#define MA_NO_GENERATION
#include "miniaudio.h"

extern "C" {
	typedef struct stb_vorbis stb_vorbis;
	extern stb_vorbis* stb_vorbis_open_filename(const char* filename, int* error, const void* alloc_buffer);
	extern int stb_vorbis_get_samples_float_interleaved(stb_vorbis* f, int channels, float* buffer, int num_floats);
	extern int stb_vorbis_seek(stb_vorbis* f, unsigned int sample_number);
	extern void stb_vorbis_close(stb_vorbis* f);
	typedef struct {
		unsigned int sample_rate;
		int channels;
		unsigned int setup_memory_required;
		unsigned int setup_temp_memory_required;
		unsigned int temp_memory_required;
		int max_frame_size;
	} stb_vorbis_info;
	extern stb_vorbis_info stb_vorbis_get_info(stb_vorbis* f);
}

namespace pmp
{
	namespace
	{
		constexpr uint32_t kOutSampleRate = 48000;
		constexpr uint32_t kOutChannels = 2;
		constexpr uint32_t kRingFrames = kOutSampleRate * 2; // 2 seconds ahead

		std::string WideToUtf8(const std::wstring& w)
		{
			if (w.empty()) return {};
			int n = WideCharToMultiByte(CP_UTF8, 0, w.c_str(), static_cast<int>(w.size()), nullptr, 0, nullptr, nullptr);
			if (n <= 0) return {};
			std::string s(n, '\0');
			WideCharToMultiByte(CP_UTF8, 0, w.c_str(), static_cast<int>(w.size()), s.data(), n, nullptr, nullptr);
			return s;
		}

		struct ActiveDecoder
		{
			AudioFormat fmt = AudioFormat::Unknown;
			drmp3 mp3{};
			bool mp3Init = false;
			drflac* flac = nullptr;
			drwav wav{};
			bool wavInit = false;
			stb_vorbis* vorbis = nullptr;
			IMFSourceReader* mfReader = nullptr;
			std::vector<float> mfLeftover;
			size_t mfLeftoverPos = 0;

			uint32_t srcRate = 44100;
			uint32_t srcChannels = 2;
			ma_data_converter converter{};
			bool convInit = false;
			bool eof = false;

			void Close()
			{
				if (convInit) { ma_data_converter_uninit(&converter, nullptr); convInit = false; }
				if (mp3Init) { drmp3_uninit(&mp3); mp3Init = false; }
				if (flac) { drflac_close(flac); flac = nullptr; }
				if (wavInit) { drwav_uninit(&wav); wavInit = false; }
				if (vorbis) { stb_vorbis_close(vorbis); vorbis = nullptr; }
				if (mfReader) { mfReader->Release(); mfReader = nullptr; }
				mfLeftover.clear();
				mfLeftoverPos = 0;
				eof = false;
				fmt = AudioFormat::Unknown;
			}

			bool Open(const TrackInfo& track)
			{
				Close();
				fmt = track.format;
				if (fmt == AudioFormat::Mp3)
				{
					if (!drmp3_init_file_w(&mp3, track.path.c_str(), nullptr)) return false;
					mp3Init = true;
					srcRate = mp3.sampleRate;
					srcChannels = mp3.channels;
				}
				else if (fmt == AudioFormat::Flac)
				{
					flac = drflac_open_file_w(track.path.c_str(), nullptr);
					if (!flac) return false;
					srcRate = flac->sampleRate;
					srcChannels = flac->channels;
				}
				else if (fmt == AudioFormat::Wav)
				{
					if (!drwav_init_file_w(&wav, track.path.c_str(), nullptr)) return false;
					wavInit = true;
					srcRate = wav.sampleRate;
					srcChannels = wav.channels;
				}
				else if (fmt == AudioFormat::Ogg)
				{
					int err = 0;
					vorbis = stb_vorbis_open_filename(WideToUtf8(track.path).c_str(), &err, nullptr);
					if (!vorbis) return false;
					auto info = stb_vorbis_get_info(vorbis);
					srcRate = info.sample_rate;
					srcChannels = static_cast<uint32_t>(info.channels);
				}
				else if (fmt == AudioFormat::M4a)
				{
					if (FAILED(MFCreateSourceReaderFromURL(track.path.c_str(), nullptr, &mfReader)) || !mfReader)
						return false;
					IMFMediaType* partial = nullptr;
					MFCreateMediaType(&partial);
					partial->SetGUID(MF_MT_MAJOR_TYPE, MFMediaType_Audio);
					partial->SetGUID(MF_MT_SUBTYPE, MFAudioFormat_Float);
					if (FAILED(mfReader->SetCurrentMediaType(MF_SOURCE_READER_FIRST_AUDIO_STREAM, nullptr, partial)))
					{
						partial->Release();
						Close();
						return false;
					}
					partial->Release();

					IMFMediaType* actual = nullptr;
					if (SUCCEEDED(mfReader->GetCurrentMediaType(MF_SOURCE_READER_FIRST_AUDIO_STREAM, &actual)) && actual)
					{
						UINT32 ch = 2, sr = 44100;
						actual->GetUINT32(MF_MT_AUDIO_NUM_CHANNELS, &ch);
						actual->GetUINT32(MF_MT_AUDIO_SAMPLES_PER_SECOND, &sr);
						srcChannels = std::max<UINT32>(1, std::min<UINT32>(8, ch));
						srcRate = std::max<UINT32>(8000, sr);
						actual->Release();
					}
				}
				else
				{
					return false;
				}

				if (srcRate == 0 || srcChannels == 0)
				{
					Close();
					return false;
				}

				ma_data_converter_config cfg = ma_data_converter_config_init(
					ma_format_f32, ma_format_f32,
					srcChannels, kOutChannels,
					srcRate, kOutSampleRate);
				if (ma_data_converter_init(&cfg, nullptr, &converter) != MA_SUCCESS)
				{
					Close();
					return false;
				}
				convInit = true;
				return true;
			}

			bool Seek(double seconds)
			{
				if (seconds < 0.0) seconds = 0.0;
				eof = false;
				uint64_t frame = static_cast<uint64_t>(seconds * static_cast<double>(srcRate));
				if (fmt == AudioFormat::Mp3 && mp3Init)
					return drmp3_seek_to_pcm_frame(&mp3, frame) == DRMP3_TRUE;
				if (fmt == AudioFormat::Flac && flac)
					return drflac_seek_to_pcm_frame(flac, frame) == DRFLAC_TRUE;
				if (fmt == AudioFormat::Wav && wavInit)
					return drwav_seek_to_pcm_frame(&wav, frame) == DRWAV_TRUE;
				if (fmt == AudioFormat::Ogg && vorbis)
					return stb_vorbis_seek(vorbis, static_cast<unsigned int>(frame)) != 0;
				if (fmt == AudioFormat::M4a && mfReader)
				{
					PROPVARIANT pos{};
					pos.vt = VT_I8;
					pos.hVal.QuadPart = static_cast<LONGLONG>(seconds * 10000000.0);
					mfLeftover.clear();
					mfLeftoverPos = 0;
					return SUCCEEDED(mfReader->SetCurrentPosition(GUID_NULL, pos));
				}
				return false;
			}

			// Reads raw float32 source PCM into srcBuf (interleaved srcChannels)
			uint64_t ReadRawFrames(float* srcBuf, uint64_t wantFrames)
			{
				if (eof) return 0;
				if (fmt == AudioFormat::Mp3 && mp3Init)
				{
					uint64_t got = drmp3_read_pcm_frames_f32(&mp3, wantFrames, srcBuf);
					if (got == 0) eof = true;
					return got;
				}
				if (fmt == AudioFormat::Flac && flac)
				{
					uint64_t got = drflac_read_pcm_frames_f32(flac, wantFrames, srcBuf);
					if (got == 0) eof = true;
					return got;
				}
				if (fmt == AudioFormat::Wav && wavInit)
				{
					uint64_t got = drwav_read_pcm_frames_f32(&wav, wantFrames, srcBuf);
					if (got == 0) eof = true;
					return got;
				}
				if (fmt == AudioFormat::Ogg && vorbis)
				{
					int got = stb_vorbis_get_samples_float_interleaved(
						vorbis, static_cast<int>(srcChannels), srcBuf, static_cast<int>(wantFrames * srcChannels));
					if (got <= 0) { eof = true; return 0; }
					return static_cast<uint64_t>(got);
				}
				if (fmt == AudioFormat::M4a && mfReader)
				{
					uint64_t totalOut = 0;
					while (totalOut < wantFrames)
					{
						if (mfLeftoverPos < mfLeftover.size())
						{
							size_t availFrames = (mfLeftover.size() - mfLeftoverPos) / srcChannels;
							size_t take = std::min<size_t>(availFrames, static_cast<size_t>(wantFrames - totalOut));
							std::memcpy(srcBuf + totalOut * srcChannels, mfLeftover.data() + mfLeftoverPos, take * srcChannels * sizeof(float));
							mfLeftoverPos += take * srcChannels;
							totalOut += take;
							continue;
						}
						mfLeftover.clear();
						mfLeftoverPos = 0;
						DWORD flags = 0;
						IMFSample* sample = nullptr;
						HRESULT hr = mfReader->ReadSample(MF_SOURCE_READER_FIRST_AUDIO_STREAM, 0, nullptr, &flags, nullptr, &sample);
						if (FAILED(hr) || (flags & MF_SOURCE_READERF_ENDOFSTREAM))
						{
							if (sample) sample->Release();
							eof = true;
							break;
						}
						if (!sample) continue;
						IMFMediaBuffer* buf = nullptr;
						if (SUCCEEDED(sample->ConvertToContiguousBuffer(&buf)) && buf)
						{
							BYTE* pData = nullptr;
							DWORD cbLen = 0;
							if (SUCCEEDED(buf->Lock(&pData, nullptr, &cbLen)) && pData && cbLen >= sizeof(float))
							{
								size_t floats = cbLen / sizeof(float);
								mfLeftover.resize(floats);
								std::memcpy(mfLeftover.data(), pData, floats * sizeof(float));
								buf->Unlock();
							}
							buf->Release();
						}
						sample->Release();
					}
					return totalOut;
				}
				eof = true;
				return 0;
			}
		};
	}

	struct AudioEngine::Impl
	{
		ma_device device{};
		bool deviceInit = false;
		ma_pcm_rb rb{};
		bool rbInit = false;

		std::thread worker;
		std::atomic<bool> quit{ false };
		std::atomic<bool> processTerminating{ false };
		std::mutex cmdMutex;
		std::condition_variable cmdCv;

		enum class CmdType { None, Play, Stop, Seek };
		CmdType pendingCmd = CmdType::None;
		TrackInfo pendingTrack;
		double pendingSeek = 0.0;

		std::mutex stateMutex;
		TrackInfo currentTrack;
		bool hasTrack = false;
		bool pausedByUser = false;
		bool pausedByGame = false;
		bool finishedNatural = false;
		uint64_t trackCounter = 0;
		std::atomic<uint64_t> playedOutFrames{ 0 };
		std::atomic<double> seekBaseSec{ 0.0 };
		std::atomic<bool> streamActive{ false };

		std::atomic<float> userVolume{ 0.75f };
		std::atomic<bool> ducked{ false };
		std::atomic<float> duckScale{ 0.25f };
		float smoothedGain = 0.75f;

		static void DataCallback(ma_device* dev, void* output, const void*, ma_uint32 frameCount)
		{
			auto* self = static_cast<Impl*>(dev->pUserData);
			float* out = static_cast<float*>(output);
			std::memset(out, 0, frameCount * kOutChannels * sizeof(float));

			const bool active = self->streamActive.load(std::memory_order_acquire);
			if (!active)
				return;

			bool isPaused = false;
			{
				std::lock_guard<std::mutex> lk(self->stateMutex);
				isPaused = self->pausedByUser || self->pausedByGame;
			}
			// Once faded smoothly to zero, freeze playback cleanly with zero frames consumed
			if (isPaused && self->smoothedGain <= 0.0005f)
			{
				self->smoothedGain = 0.0f;
				return;
			}

			ma_uint32 remain = frameCount;
			ma_uint32 offset = 0;
			while (remain > 0)
			{
				ma_uint32 avail = remain;
				void* pRead = nullptr;
				if (ma_pcm_rb_acquire_read(&self->rb, &avail, &pRead) != MA_SUCCESS || avail == 0)
					break;
				std::memcpy(out + offset * kOutChannels, pRead, avail * kOutChannels * sizeof(float));
				ma_pcm_rb_commit_read(&self->rb, avail);
				offset += avail;
				remain -= avail;
			}
			self->playedOutFrames.fetch_add(offset, std::memory_order_relaxed);

			const float targetGain = isPaused ? 0.0f
				: (self->userVolume.load(std::memory_order_relaxed) *
				   (self->ducked.load(std::memory_order_relaxed) ? self->duckScale.load(std::memory_order_relaxed) : 1.0f));
			const float alpha = isPaused ? 0.00022f : 0.0012f;
			for (ma_uint32 i = 0; i < frameCount; ++i)
			{
				if (isPaused)
					self->smoothedGain *= (1.0f - alpha);
				else
					self->smoothedGain += (targetGain - self->smoothedGain) * alpha;
				out[i * 2 + 0] *= self->smoothedGain;
				out[i * 2 + 1] *= self->smoothedGain;
			}
			if (isPaused && self->smoothedGain <= 0.0005f)
				self->smoothedGain = 0.0f;
		}

		void WorkerMain()
		{
			CoInitializeEx(nullptr, COINIT_MULTITHREADED);
			MFStartup(MF_VERSION, MFSTARTUP_LITE);

			ActiveDecoder dec;
			std::vector<float> srcBuf(8192 * 4);
			std::vector<float> outBuf(16384 * 2);

			while (!quit.load())
			{
				CmdType cmd = CmdType::None;
				TrackInfo nextTrack;
				double seekTarget = 0.0;
				{
					std::unique_lock<std::mutex> lk(cmdMutex);
					if (pendingCmd == CmdType::None && (!streamActive.load() || ma_pcm_rb_available_write(&rb) < 2048))
						cmdCv.wait_for(lk, std::chrono::milliseconds(15));
					cmd = pendingCmd;
					pendingCmd = CmdType::None;
					if (cmd == CmdType::Play) nextTrack = pendingTrack;
					if (cmd == CmdType::Seek) seekTarget = pendingSeek;
				}

				if (quit.load()) break;

				if (cmd == CmdType::Stop)
				{
					streamActive.store(false);
					dec.Close();
					ma_pcm_rb_reset(&rb);
					std::lock_guard<std::mutex> lk(stateMutex);
					hasTrack = false;
					continue;
				}

				if (cmd == CmdType::Play)
				{
					streamActive.store(false);
					ma_pcm_rb_reset(&rb);
					if (dec.Open(nextTrack))
					{
						playedOutFrames.store(0);
						seekBaseSec.store(0.0);
						{
							std::lock_guard<std::mutex> lk(stateMutex);
							currentTrack = nextTrack;
							hasTrack = true;
							pausedByUser = false;
							finishedNatural = false;
							++trackCounter;
						}
						streamActive.store(true);
					}
					else
					{
						log::Warn("Failed to open track for playback: %s", nextTrack.filenameUtf8.c_str());
						std::lock_guard<std::mutex> lk(stateMutex);
						finishedNatural = true;
					}
				}
				else if (cmd == CmdType::Seek && dec.fmt != AudioFormat::Unknown)
				{
					streamActive.store(false);
					ma_pcm_rb_reset(&rb);
					dec.Seek(seekTarget);
					playedOutFrames.store(0);
					seekBaseSec.store(seekTarget);
					streamActive.store(true);
				}

				if (!streamActive.load() || dec.fmt == AudioFormat::Unknown)
					continue;

				while (!quit.load() && streamActive.load())
				{
					{
						std::lock_guard<std::mutex> lk(cmdMutex);
						if (pendingCmd != CmdType::None) break;
					}
					ma_uint32 canWrite = ma_pcm_rb_available_write(&rb);
					if (canWrite < 2048) break;

					ma_uint64 srcNeed = 0;
					if (ma_data_converter_get_required_input_frame_count(&dec.converter, std::min<ma_uint32>(canWrite, 4096), &srcNeed) != MA_SUCCESS || srcNeed == 0)
						srcNeed = 2048;
					if (srcBuf.size() < (srcNeed + 16) * dec.srcChannels)
						srcBuf.resize((srcNeed + 16) * dec.srcChannels);

					ma_uint64 srcRead = dec.ReadRawFrames(srcBuf.data(), std::max<ma_uint64>(srcNeed, 256));
					if (srcRead > 0)
					{
						ma_uint64 inCount = srcRead;
						ma_uint64 outCount = canWrite;
						if (outBuf.size() < outCount * kOutChannels)
							outBuf.resize(outCount * kOutChannels);
						ma_data_converter_process_pcm_frames(&dec.converter, srcBuf.data(), &inCount, outBuf.data(), &outCount);

						ma_uint32 off = 0;
						ma_uint32 left = static_cast<ma_uint32>(outCount);
						while (left > 0)
						{
							ma_uint32 chunk = left;
							void* pWrite = nullptr;
							if (ma_pcm_rb_acquire_write(&rb, &chunk, &pWrite) != MA_SUCCESS || chunk == 0) break;
							std::memcpy(pWrite, outBuf.data() + off * kOutChannels, chunk * kOutChannels * sizeof(float));
							ma_pcm_rb_commit_write(&rb, chunk);
							off += chunk;
							left -= chunk;
						}
					}

					if (dec.eof && ma_pcm_rb_available_read(&rb) == 0)
					{
						streamActive.store(false);
						dec.Close();
						std::lock_guard<std::mutex> lk(stateMutex);
						finishedNatural = true;
						break;
					}
					if (dec.eof) break;
				}
			}

			dec.Close();
			MFShutdown();
			CoUninitialize();
		}
	};

	AudioEngine::AudioEngine() : m(new Impl) {}
	AudioEngine::~AudioEngine()
	{
		if (m && m->processTerminating.load(std::memory_order_acquire))
			return;
		Shutdown();
		delete m;
		m = nullptr;
	}

	bool AudioEngine::Init()
	{
		if (m->deviceInit) return true;
		if (ma_pcm_rb_init(ma_format_f32, kOutChannels, kRingFrames, nullptr, nullptr, &m->rb) != MA_SUCCESS)
		{
			log::Error("ma_pcm_rb_init failed");
			return false;
		}
		m->rbInit = true;

		ma_device_config cfg = ma_device_config_init(ma_device_type_playback);
		cfg.playback.format = ma_format_f32;
		cfg.playback.channels = kOutChannels;
		cfg.sampleRate = kOutSampleRate;
		cfg.dataCallback = Impl::DataCallback;
		cfg.pUserData = m;

		if (ma_device_init(nullptr, &cfg, &m->device) != MA_SUCCESS)
		{
			log::Error("ma_device_init (WASAPI) failed");
			ma_pcm_rb_uninit(&m->rb);
			m->rbInit = false;
			return false;
		}
		m->deviceInit = true;
		ma_device_start(&m->device);

		m->quit.store(false);
		m->worker = std::thread(&Impl::WorkerMain, m);
		log::Info("AudioEngine initialized (48kHz stereo WASAPI lock-free streamer)");
		return true;
	}

	void AudioEngine::PrepareProcessTermination()
	{
		if (!m) return;
		m->processTerminating.store(true, std::memory_order_release);
		m->quit.store(true, std::memory_order_release);
		m->cmdCv.notify_all();
	}

	void AudioEngine::Shutdown()
	{
		if (!m || m->processTerminating.load(std::memory_order_acquire))
			return;
		m->quit.store(true);
		m->cmdCv.notify_all();
		if (m->worker.joinable()) m->worker.join();
		if (m->deviceInit) { ma_device_uninit(&m->device); m->deviceInit = false; }
		if (m->rbInit) { ma_pcm_rb_uninit(&m->rb); m->rbInit = false; }
	}

	bool AudioEngine::PlayTrack(const TrackInfo& track)
	{
		{
			std::lock_guard<std::mutex> lk(m->cmdMutex);
			m->pendingCmd = Impl::CmdType::Play;
			m->pendingTrack = track;
		}
		m->cmdCv.notify_one();
		return true;
	}

	void AudioEngine::Stop()
	{
		{
			std::lock_guard<std::mutex> lk(m->cmdMutex);
			m->pendingCmd = Impl::CmdType::Stop;
		}
		m->cmdCv.notify_one();
	}

	void AudioEngine::SetUserPaused(bool paused)
	{
		std::lock_guard<std::mutex> lk(m->stateMutex);
		m->pausedByUser = paused;
	}

	void AudioEngine::ToggleUserPaused()
	{
		std::lock_guard<std::mutex> lk(m->stateMutex);
		if (m->hasTrack) m->pausedByUser = !m->pausedByUser;
	}

	void AudioEngine::SetGamePaused(bool paused)
	{
		std::lock_guard<std::mutex> lk(m->stateMutex);
		m->pausedByGame = paused;
	}

	void AudioEngine::SeekSeconds(double seconds)
	{
		{
			std::lock_guard<std::mutex> lk(m->cmdMutex);
			m->pendingCmd = Impl::CmdType::Seek;
			m->pendingSeek = seconds;
		}
		m->cmdCv.notify_one();
	}

	void AudioEngine::SetUserVolume(float linear01)
	{
		// Perceptual acoustic curve so 0%..100% steps match human loudness naturally (50% = comfortable mid, 0% = pure silence)
		const float c = std::max(0.0f, std::min(1.0f, linear01));
		const float perceptual = (c <= 0.001f) ? 0.0f : std::pow(c, 1.85f);
		m->userVolume.store(perceptual, std::memory_order_release);
	}

	void AudioEngine::SetDucking(bool duck, float duckScale01)
	{
		m->duckScale.store(std::max(0.0f, std::min(1.0f, duckScale01)));
		m->ducked.store(duck);
	}

	PlaybackSnapshot AudioEngine::GetSnapshot()
	{
		PlaybackSnapshot s;
		std::lock_guard<std::mutex> lk(m->stateMutex);
		s.hasTrack = m->hasTrack;
		s.pausedByUser = m->pausedByUser;
		s.pausedByGame = m->pausedByGame;
		s.finishedNaturally = m->finishedNatural;
		s.isPlaying = m->hasTrack && !m->pausedByUser && !m->pausedByGame && m->streamActive.load();
		s.currentTrack = m->currentTrack;
		s.durationSec = m->currentTrack.durationSec;
		s.positionSec = m->seekBaseSec.load() + static_cast<double>(m->playedOutFrames.load()) / static_cast<double>(kOutSampleRate);
		if (s.durationSec > 0.0 && s.positionSec > s.durationSec) s.positionSec = s.durationSec;
		s.trackChangeCounter = m->trackCounter;
		return s;
	}

	bool AudioEngine::ConsumeNaturalFinish()
	{
		std::lock_guard<std::mutex> lk(m->stateMutex);
		bool f = m->finishedNatural;
		m->finishedNatural = false;
		return f;
	}

	bool AudioEngine::TestDecodeFileHead(const TrackInfo& track, uint32_t maxFrames)
	{
		CoInitializeEx(nullptr, COINIT_MULTITHREADED);
		MFStartup(MF_VERSION, MFSTARTUP_LITE);
		ActiveDecoder dec;
		bool ok = dec.Open(track);
		if (ok)
		{
			std::vector<float> buf(maxFrames * dec.srcChannels);
			ok = dec.ReadRawFrames(buf.data(), maxFrames) > 0;
		}
		dec.Close();
		MFShutdown();
		CoUninitialize();
		return ok;
	}
}
