#include "library.hh"
#include "log.hh"

#include <Windows.h>
#include <mfapi.h>
#include <mfidl.h>
#include <mfreadwrite.h>
#include <propvarutil.h>

#include <algorithm>
#include <cctype>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <random>
#include <set>

#include "dr_mp3.h"
#include "dr_flac.h"
#include "dr_wav.h"

extern "C" {
	typedef struct stb_vorbis stb_vorbis;
	extern stb_vorbis* stb_vorbis_open_filename(const char* filename, int* error, const void* alloc_buffer);
	extern float stb_vorbis_stream_length_in_seconds(stb_vorbis* f);
	extern void stb_vorbis_close(stb_vorbis* f);
}

namespace fs = std::filesystem;

namespace pmp
{
	namespace
	{
		std::string WideToUtf8(const std::wstring& w)
		{
			if (w.empty()) return {};
			int len = WideCharToMultiByte(CP_UTF8, 0, w.c_str(), static_cast<int>(w.size()), nullptr, 0, nullptr, nullptr);
			if (len <= 0) return {};
			std::string out(len, '\0');
			WideCharToMultiByte(CP_UTF8, 0, w.c_str(), static_cast<int>(w.size()), out.data(), len, nullptr, nullptr);
			return out;
		}

		std::wstring Utf8ToWide(const std::string& s)
		{
			if (s.empty()) return {};
			int len = MultiByteToWideChar(CP_UTF8, 0, s.c_str(), static_cast<int>(s.size()), nullptr, 0);
			if (len <= 0) return {};
			std::wstring out(len, L'\0');
			MultiByteToWideChar(CP_UTF8, 0, s.c_str(), static_cast<int>(s.size()), out.data(), len);
			return out;
		}

		std::string ToLowerAscii(std::string s)
		{
			for (char& c : s) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
			return s;
		}

		std::string TrimUtf8(std::string s)
		{
			while (!s.empty() && (s.back() == '\0' || s.back() == '\r' || s.back() == '\n' || std::isspace(static_cast<unsigned char>(s.back()))))
				s.pop_back();
			size_t b = 0;
			while (b < s.size() && std::isspace(static_cast<unsigned char>(s[b])))
				++b;
			return s.substr(b);
		}

		std::string CleanFilenameDisplay(const std::string& stem)
		{
			std::string s = stem;
			for (char& c : s)
			{
				if (c == '_') c = ' ';
			}
			size_t b = 0;
			while (b < s.size() && (s[b] == '-' || s[b] == ' ')) ++b;
			return TrimUtf8(s.substr(b));
		}

		bool ContainsSiteOrJunkTokenCI(const std::string& lowerText)
		{
			static constexpr const char* kTokens[] = {
				"isongs", "sensongs", "naasong", "atozmp3", "atoztelugump3",
				"pagalworld", "doregama", "drgm", "telugump3", "cinemelody",
				"mazamp3", "telugu4u", "djmaza", "freetelugu", "teluguwap",
				"masstamilan", "mr-jatt", "mp3beet", "myteluguwap", "filmysong",
				"songspk", "ezmp3", "dodoconverter", "320kbps", "fundesi",
				"mp3cut", "southmp3", "spotify-downloader", "spotidown",
				"y2meta", "y2mate", "yt1s", "x2download", "snapsave",
				"savefrom", "snapinsta", "kbps", "aetrim",
				"free mp3 or itunes", "dwarxwkase", "dwarxwkasne", "klkr342vkau", "myh5xtfug-i"
			};
			for (const char* tok : kTokens)
			{
				if (lowerText.find(tok) != std::string::npos)
					return true;
			}
			return false;
		}

		bool IsDigitsOrTimestampTitle(const std::string& s)
		{
			if (s.empty()) return true;
			size_t digits = 0;
			for (unsigned char c : s)
			{
				if (c >= '0' && c <= '9') ++digits;
				else if (c != '-' && c != '_' && c != '.' && c != ' ') return false;
			}
			return digits >= 6;
		}

		bool IsProtectedNumericPrefix(const std::string& lower)
		{
			auto sw = [&](const char* p) { return lower.rfind(p, 0) == 0; };
			if (sw("1-nenokkadine") || sw("23 theme") || sw("24k") || sw("90ml") || sw("7up") || sw("7 g ") || sw("7g ") || sw("3 ("))
				return true;
			if (lower.size() >= 5 && lower[0] == '2' && lower[1] == '0' && std::isdigit(static_cast<unsigned char>(lower[2])) &&
			    std::isdigit(static_cast<unsigned char>(lower[3])) && lower[4] == '-')
				return true;
			if (IsDigitsOrTimestampTitle(lower))
				return true;
			return false;
		}

		std::string StripZeroWidthAndSpaces(std::string s)
		{
			std::string out;
			out.reserve(s.size());
			for (size_t i = 0; i < s.size();)
			{
				uint8_t c0 = static_cast<uint8_t>(s[i]);
				if (c0 == 0xEF && i + 2 < s.size() && static_cast<uint8_t>(s[i + 1]) == 0xBB && static_cast<uint8_t>(s[i + 2]) == 0xBF)
				{
					i += 3; continue;
				}
				if (c0 == 0xE2 && i + 2 < s.size() && static_cast<uint8_t>(s[i + 1]) == 0x80 &&
				    static_cast<uint8_t>(s[i + 2]) >= 0x8B && static_cast<uint8_t>(s[i + 2]) <= 0x8F)
				{
					i += 3; continue;
				}
				if (c0 == 0xC2 && i + 1 < s.size() && static_cast<uint8_t>(s[i + 1]) == 0xA0)
				{
					out.push_back(' ');
					i += 2; continue;
				}
				out.push_back(s[i]);
				++i;
			}
			return out;
		}

		std::string StripLeadDashAndPunct(std::string s)
		{
			while (!s.empty())
			{
				s = TrimUtf8(s);
				if (s.empty()) break;
				if (s[0] == '-' || s[0] == '_' || s[0] == ':')
				{
					s.erase(s.begin());
					continue;
				}
				if (s.size() >= 3 && static_cast<uint8_t>(s[0]) == 0xE2 && static_cast<uint8_t>(s[1]) == 0x80 &&
				    (static_cast<uint8_t>(s[2]) == 0x93 || static_cast<uint8_t>(s[2]) == 0x94))
				{
					s.erase(0, 3);
					continue;
				}
				if (s.size() >= 4 && std::memcmp(s.data(), "\xF0\x9F\x8E\xA7", 4) == 0) // headphone emoji
				{
					s.erase(0, 4);
					continue;
				}
				break;
			}
			return TrimUtf8(s);
		}

		bool StripKnownBracketBlock(std::string& s, char openCh, char closeCh, bool stripDimOrEmptyOnly = false)
		{
			bool anyRemoved = false;
			size_t pos = 0;
			while ((pos = s.find(openCh, pos)) != std::string::npos)
			{
				size_t end = s.find(closeCh, pos + 1);
				if (end == std::string::npos) break;
				std::string inner = TrimUtf8(s.substr(pos + 1, end - pos - 1));
				std::string low = ToLowerAscii(inner);
				bool remove = false;
				if (inner.empty() && openCh == '(')
					remove = true;
				else if (openCh == '(' && low == "youtube")
					remove = true;
				else if (!stripDimOrEmptyOnly && ContainsSiteOrJunkTokenCI(low))
					remove = true;
				else if (openCh == '(')
				{
					// Match dimension patterns like "70 x 80" or "676 x 80"
					size_t xPos = low.find('x');
					if (xPos != std::string::npos && xPos > 0 && xPos + 1 < low.size())
					{
						std::string L = TrimUtf8(low.substr(0, xPos));
						std::string R = TrimUtf8(low.substr(xPos + 1));
						auto allDigits = [](const std::string& t) {
							return !t.empty() && t.size() <= 4 && std::all_of(t.begin(), t.end(), [](unsigned char c) { return std::isdigit(c) != 0; });
						};
						if (allDigits(L) && allDigits(R)) remove = true;
					}
				}
				if (remove)
				{
					s.erase(pos, end - pos + 1);
					anyRemoved = true;
				}
				else
				{
					pos = end + 1;
				}
			}
			return anyRemoved;
		}

		std::string ReadUtf16OrLatin(const uint8_t* data, size_t len)
		{
			if (!data || len == 0) return {};
			uint8_t enc = data[0];
			const uint8_t* payload = data + 1;
			size_t plen = len - 1;
			if (plen == 0) return {};

			if (enc == 0)
			{
				std::wstring ws;
				ws.reserve(plen);
				for (size_t i = 0; i < plen && payload[i] != 0; ++i)
					ws.push_back(static_cast<wchar_t>(payload[i]));
				return TrimUtf8(WideToUtf8(ws));
			}
			if (enc == 3)
			{
				size_t z = 0;
				while (z < plen && payload[z] != 0) ++z;
				return TrimUtf8(std::string(reinterpret_cast<const char*>(payload), z));
			}
			if ((enc == 1 || enc == 2) && plen >= 2)
			{
				bool le = true;
				size_t start = 0;
				if (payload[0] == 0xFF && payload[1] == 0xFE) { le = true; start = 2; }
				else if (payload[0] == 0xFE && payload[1] == 0xFF) { le = false; start = 2; }
				else if (enc == 2) { le = false; }

				std::wstring ws;
				for (size_t i = start; i + 1 < plen; i += 2)
				{
					uint16_t ch = le ? static_cast<uint16_t>(payload[i] | (payload[i + 1] << 8))
					                 : static_cast<uint16_t>((payload[i] << 8) | payload[i + 1]);
					if (ch == 0) break;
					ws.push_back(static_cast<wchar_t>(ch));
				}
				return TrimUtf8(WideToUtf8(ws));
			}
			return {};
		}

		void ParseMp3Tags(const std::wstring& path, std::string& title, std::string& artist, std::string& album)
		{
			FILE* f = _wfopen(path.c_str(), L"rb");
			if (!f) return;

			uint8_t hdr[10]{};
			if (std::fread(hdr, 1, 10, f) == 10 && std::memcmp(hdr, "ID3", 3) == 0 && (hdr[3] == 3 || hdr[3] == 4))
			{
				uint32_t tagSize = ((hdr[6] & 0x7F) << 21) | ((hdr[7] & 0x7F) << 14) | ((hdr[8] & 0x7F) << 7) | (hdr[9] & 0x7F);
				tagSize = std::min<uint32_t>(tagSize, 512 * 1024);
				std::vector<uint8_t> buf(tagSize);
				if (tagSize > 0 && std::fread(buf.data(), 1, tagSize, f) == tagSize)
				{
					size_t pos = 0;
					while (pos + 10 <= buf.size())
					{
						if (buf[pos] == 0) break;
						char id[5]{};
						std::memcpy(id, buf.data() + pos, 4);
						uint32_t fsize = (hdr[3] == 4)
							? (((buf[pos + 4] & 0x7F) << 21) | ((buf[pos + 5] & 0x7F) << 14) | ((buf[pos + 6] & 0x7F) << 7) | (buf[pos + 7] & 0x7F))
							: ((buf[pos + 4] << 24) | (buf[pos + 5] << 16) | (buf[pos + 6] << 8) | buf[pos + 7]);
						pos += 10;
						if (fsize == 0 || pos + fsize > buf.size()) break;
						if (std::strcmp(id, "TIT2") == 0 && title.empty()) title = ReadUtf16OrLatin(buf.data() + pos, fsize);
						else if (std::strcmp(id, "TPE1") == 0 && artist.empty()) artist = ReadUtf16OrLatin(buf.data() + pos, fsize);
						else if (std::strcmp(id, "TALB") == 0 && album.empty()) album = ReadUtf16OrLatin(buf.data() + pos, fsize);
						pos += fsize;
					}
				}
			}

			if (title.empty() || artist.empty())
			{
				if (_fseeki64(f, -128, SEEK_END) == 0)
				{
					uint8_t tail[128]{};
					if (std::fread(tail, 1, 128, f) == 128 && std::memcmp(tail, "TAG", 3) == 0)
					{
						auto asciiTail = [&](int off, int len) {
							std::wstring ws;
							for (int i = 0; i < len && tail[off + i] != 0; ++i)
								ws.push_back(static_cast<wchar_t>(tail[off + i]));
							return TrimUtf8(WideToUtf8(ws));
						};
						if (title.empty()) title = asciiTail(3, 30);
						if (artist.empty()) artist = asciiTail(33, 30);
						if (album.empty()) album = asciiTail(63, 30);
					}
				}
			}
			std::fclose(f);
		}

		double ProbeDuration(const std::wstring& path, AudioFormat fmt)
		{
			if (fmt == AudioFormat::Mp3)
			{
				drmp3 mp3{};
				if (drmp3_init_file_w(&mp3, path.c_str(), nullptr))
				{
					drmp3_uint64 frames = drmp3_get_pcm_frame_count(&mp3);
					double sr = mp3.sampleRate > 0 ? static_cast<double>(mp3.sampleRate) : 44100.0;
					drmp3_uninit(&mp3);
					return static_cast<double>(frames) / sr;
				}
			}
			else if (fmt == AudioFormat::Flac)
			{
				drflac* flac = drflac_open_file_w(path.c_str(), nullptr);
				if (flac)
				{
					double dur = flac->sampleRate > 0 ? static_cast<double>(flac->totalPCMFrameCount) / static_cast<double>(flac->sampleRate) : 0.0;
					drflac_close(flac);
					return dur;
				}
			}
			else if (fmt == AudioFormat::Wav)
			{
				drwav wav{};
				if (drwav_init_file_w(&wav, path.c_str(), nullptr))
				{
					double dur = wav.sampleRate > 0 ? static_cast<double>(wav.totalPCMFrameCount) / static_cast<double>(wav.sampleRate) : 0.0;
					drwav_uninit(&wav);
					return dur;
				}
			}
			else if (fmt == AudioFormat::Ogg)
			{
				std::string utf8 = WideToUtf8(path);
				int err = 0;
				stb_vorbis* v = stb_vorbis_open_filename(utf8.c_str(), &err, nullptr);
				if (v)
				{
					double dur = static_cast<double>(stb_vorbis_stream_length_in_seconds(v));
					stb_vorbis_close(v);
					return dur;
				}
			}
			else if (fmt == AudioFormat::M4a)
			{
				IMFSourceReader* reader = nullptr;
				if (SUCCEEDED(MFCreateSourceReaderFromURL(path.c_str(), nullptr, &reader)) && reader)
				{
					PROPVARIANT var{};
					PropVariantInit(&var);
					double dur = 0.0;
					if (SUCCEEDED(reader->GetPresentationAttribute(MF_SOURCE_READER_MEDIASOURCE, MF_PD_DURATION, &var)))
					{
						if (var.vt == VT_UI8)
							dur = static_cast<double>(var.uhVal.QuadPart) / 10000000.0;
					}
					PropVariantClear(&var);
					reader->Release();
					return dur;
				}
			}
			return 0.0;
		}
	}

	void EnsureDefaultMusicFolders(const std::wstring& musicRoot)
	{
		std::error_code ec;
		fs::path root(musicRoot);
		fs::create_directories(root, ec);
		fs::create_directories(root / L"playlists", ec);
		fs::create_directories(root / L"Photos", ec);
		fs::create_directories(root / L"Wallpapers", ec);

		// Only create a starter My_Playlist folder if the user has NO custom folders yet!
		bool hasUserSubfolder = false;
		for (auto& entry : fs::directory_iterator(root, ec))
		{
			if (entry.is_directory(ec))
			{
				std::string name = ToLowerAscii(WideToUtf8(entry.path().filename().wstring()));
				if (name != "playlists" && name != "photos" && name != "wallpapers")
				{
					hasUserSubfolder = true;
					break;
				}
			}
		}
		if (!hasUserSubfolder)
			fs::create_directories(root / L"My_Playlist", ec);

		fs::path wallGuide = root / L"Wallpapers" / L"PUT-CUSTOM-WALLPAPERS-HERE.txt";
		if (!fs::exists(wallGuide, ec))
		{
			std::ofstream wout(wallGuide, std::ios::out | std::ios::trunc);
			if (wout)
			{
				wout << "Drop your OWN custom mobile wallpaper images here (.png, .jpg, .jpeg, .bmp)!\n"
				     << "Then open Wei Shen's Phone -> Settings -> Wallpaper to switch live anytime.\n"
				     << "Recommended Portrait Ratio : 5:8 / 10:16 (exact Wei LCD ratio 235:372, e.g. 720x1140 or 1080x1710;\n"
				     << "                             standard 9:16 phone wallpapers like 1080x1920 also fit cleanly via center-crop!)\n"
				     << "Select 'Mod 182' anytime to let Wei Shen's Wallpaper Phone Mod 182 show through!\n";
			}
		}

		fs::path readme = root / L"PUT-YOUR-SONGS-HERE.txt";
		if (!fs::exists(readme, ec))
		{
			std::ofstream out(readme, std::ios::out | std::ios::trunc);
			if (out)
			{
				out << "Create ANY playlist folder names you want right here (e.g. My_Playlist\\, HipHop\\, Phonk\\, Telugu\\)!\n"
				    << "Drop your OWN .mp3, .flac, .wav, .ogg, or .m4a songs inside any subfolder.\n"
				    << "Inside Sleeping Dogs DE, pull out Wei Shen's Phone (Up Arrow / D-Pad Up) and select Music!\n"
				    << "Search songs ('/' or Ctrl+F), Like (F) tracks, queue Play Next (N), or manage playlists anytime.\n"
				    << "NOTE: No copyrighted music or wallpaper images are bundled with this mod.\n";
			}
		}
	}

	AudioFormat DetectAndValidateAudioFile(const std::wstring& path)
	{
		std::string ext = ToLowerAscii(WideToUtf8(fs::path(path).extension().wstring()));
		FILE* f = _wfopen(path.c_str(), L"rb");
		if (!f) return AudioFormat::Unknown;

		uint8_t hdr[64]{};
		size_t n = std::fread(hdr, 1, sizeof(hdr), f);
		std::fclose(f);
		if (n < 12) return AudioFormat::Unknown;

		bool hasFtyp = (std::memcmp(hdr + 4, "ftyp", 4) == 0);
		if (ext == ".mp4" || ext == ".opus" || ext == ".mkv" || ext == ".webm")
			return AudioFormat::Unknown;

		if (ext == ".mp3")
		{
			if (hasFtyp) return AudioFormat::Unknown;
			if (std::memcmp(hdr, "ID3", 3) == 0) return AudioFormat::Mp3;
			if (hdr[0] == 0xFF && (hdr[1] & 0xE0) == 0xE0) return AudioFormat::Mp3;
			return AudioFormat::Mp3;
		}
		if (ext == ".flac")
		{
			if (std::memcmp(hdr, "fLaC", 4) == 0 || std::memcmp(hdr, "ID3", 3) == 0)
				return AudioFormat::Flac;
			return AudioFormat::Unknown;
		}
		if (ext == ".wav")
		{
			return (std::memcmp(hdr, "RIFF", 4) == 0 && std::memcmp(hdr + 8, "WAVE", 4) == 0)
				? AudioFormat::Wav
				: AudioFormat::Unknown;
		}
		if (ext == ".ogg")
		{
			if (std::memcmp(hdr, "OggS", 4) != 0) return AudioFormat::Unknown;
			for (size_t i = 0; i + 8 <= n; ++i)
			{
				if (std::memcmp(hdr + i, "OpusHead", 8) == 0) return AudioFormat::Unknown;
			}
			return AudioFormat::Ogg;
		}
		if (ext == ".m4a" || ext == ".aac")
		{
			if (ext == ".m4a" && !hasFtyp) return AudioFormat::Unknown;
			return AudioFormat::M4a;
		}
		return AudioFormat::Unknown;
	}

	LibraryScanResult ScanMusicLibrary(const std::wstring& musicRoot)
	{
		LibraryScanResult res;
		std::error_code ec;
		fs::path root(musicRoot);
		if (!fs::exists(root, ec))
			return res;

		bool mfInited = SUCCEEDED(MFStartup(MF_VERSION, MFSTARTUP_LITE));
		std::set<std::string> folderSet;

		for (auto it = fs::recursive_directory_iterator(root, fs::directory_options::skip_permission_denied, ec);
		     !ec && it != fs::recursive_directory_iterator();
		     ++it)
		{
			if (!it->is_regular_file(ec)) continue;
			fs::path p = it->path();
			fs::path rel = fs::relative(p, root, ec);
			auto relIt = rel.begin();
			// Skip internal playlists/, Photos/, and Wallpapers/ folders during audio scan
			if (relIt != rel.end())
			{
				const std::string topDir = ToLowerAscii(WideToUtf8(relIt->wstring()));
				if (topDir == "playlists" || topDir == "photos" || topDir == "wallpapers")
					continue;
			}

			std::string ext = ToLowerAscii(WideToUtf8(p.extension().wstring()));
			if (ext == ".txt" || ext == ".ini" || ext == ".md" || ext == ".png" || ext == ".jpg" || ext == ".jpeg" || ext == ".bmp" || ext == ".webp")
				continue;

			AudioFormat fmt = DetectAndValidateAudioFile(p.wstring());
			if (fmt == AudioFormat::Unknown)
			{
				++res.skippedIncompatible;
				log::Warn("Skipped unsupported/invalid audio file: %s", WideToUtf8(p.filename().wstring()).c_str());
				continue;
			}

			double dur = ProbeDuration(p.wstring(), fmt);
			if (dur <= 0.05)
			{
				++res.skippedIncompatible;
				log::Warn("Skipped unplayable/0s file: %s", WideToUtf8(p.filename().wstring()).c_str());
				continue;
			}

			TrackInfo t;
			t.path = p.wstring();
			t.relPathUtf8 = WideToUtf8(rel.generic_wstring());
			t.filenameUtf8 = WideToUtf8(p.filename().wstring());
			if (relIt != rel.end() && std::next(relIt) != rel.end())
				t.folder = WideToUtf8(relIt->wstring());
			else
				t.folder = "General";

			folderSet.insert(t.folder);
			t.format = fmt;
			t.durationSec = dur;
			switch (fmt)
			{
			case AudioFormat::Mp3:  t.formatTag = "MP3"; break;
			case AudioFormat::Flac: t.formatTag = "FLAC"; break;
			case AudioFormat::Wav:  t.formatTag = "WAV"; break;
			case AudioFormat::Ogg:  t.formatTag = "OGG"; break;
			case AudioFormat::M4a:  t.formatTag = "M4A"; break;
			default:                t.formatTag = "UNK"; break;
			}

			if (fmt == AudioFormat::Mp3)
				ParseMp3Tags(t.path, t.title, t.artist, t.album);

			std::string stemUtf8 = WideToUtf8(p.stem().wstring());
			std::string cleanStem = CleanDisplayTitle(stemUtf8);
			if (!t.title.empty())
				t.title = CleanDisplayTitle(t.title);
			if (t.title.empty() || IsDigitsOrTimestampTitle(t.title))
				t.title = cleanStem;
			if (t.title.empty())
				t.title = CleanFilenameDisplay(stemUtf8);

			t.artist = CleanDisplayArtist(t.artist);
			if (t.artist.empty())
				t.artist = t.folder;

			res.tracks.push_back(std::move(t));
		}

		if (mfInited) MFShutdown();

		std::sort(res.tracks.begin(), res.tracks.end(), [](const TrackInfo& a, const TrackInfo& b) {
			if (a.folder != b.folder) return a.folder < b.folder;
			return ToLowerAscii(a.title) < ToLowerAscii(b.title);
		});

		for (const auto& f : folderSet)
			res.folderNames.push_back(f);

		log::Info("Library scan complete: %zu tracks across %zu folders (%zu skipped)",
			res.tracks.size(), folderSet.size(), res.skippedIncompatible);
		return res;
	}

	std::string SanitizePlaylistName(const std::string& raw)
	{
		std::string s = TrimUtf8(raw);
		std::string out;
		for (char c : s)
		{
			if (std::isalnum(static_cast<unsigned char>(c)) || c == ' ' || c == '-' || c == '_')
				out.push_back(c);
		}
		out = TrimUtf8(out);
		if (out == "All" || out == "Liked")
			return "";
		return out;
	}

	CustomPlaylistMap LoadCustomPlaylists(const std::wstring& musicRoot)
	{
		CustomPlaylistMap out;
		out["Liked"] = {}; // Always available
		std::error_code ec;
		fs::path plDir = fs::path(musicRoot) / L"playlists";
		if (!fs::exists(plDir, ec))
			return out;

		for (auto& entry : fs::directory_iterator(plDir, ec))
		{
			if (!entry.is_regular_file(ec)) continue;
			if (ToLowerAscii(WideToUtf8(entry.path().extension().wstring())) != ".txt") continue;

			std::string name = WideToUtf8(entry.path().stem().wstring());
			std::string lower = ToLowerAscii(name);
			if (name.empty() || lower == "all" || lower == "put-custom-playlists-info" ||
			    lower == "put-your-songs-here" || lower == "readme")
			{
				continue;
			}

			std::vector<std::string> items;
			std::ifstream in(entry.path(), std::ios::in);
			std::string line;
			while (std::getline(in, line))
			{
				line = TrimUtf8(line);
				if (!line.empty() && line[0] != '#')
					items.push_back(line);
			}
			out[name] = std::move(items);
		}
		return out;
	}

	bool SaveCustomPlaylist(const std::wstring& musicRoot, const std::string& name, const std::vector<std::string>& relPaths)
	{
		if (name.empty() || name == "All") return false;
		std::error_code ec;
		fs::path plDir = fs::path(musicRoot) / L"playlists";
		fs::create_directories(plDir, ec);
		fs::path file = plDir / Utf8ToWide(name + ".txt");
		std::ofstream out(file, std::ios::out | std::ios::trunc);
		if (!out) return false;
		for (const auto& p : relPaths)
			out << p << '\n';
		return true;
	}

	std::vector<size_t> BuildShuffledIndices(const std::vector<TrackInfo>& tracks, const std::vector<size_t>& subsetIndices, uint32_t seed)
	{
		std::vector<size_t> pool = subsetIndices;
		std::mt19937 rng(seed ? seed : GetTickCount());
		std::shuffle(pool.begin(), pool.end(), rng);

		std::vector<size_t> out;
		out.reserve(pool.size());
		while (!pool.empty())
		{
			size_t pick = 0;
			if (!out.empty() && pool.size() > 1)
			{
				const TrackInfo& prev = tracks[out.back()];
				std::string prevKey = !prev.album.empty() ? ToLowerAscii(prev.album) : ToLowerAscii(prev.artist);
				const size_t look = std::min<size_t>(10, pool.size());
				for (size_t i = 0; i < look; ++i)
				{
					const TrackInfo& cand = tracks[pool[i]];
					std::string candKey = !cand.album.empty() ? ToLowerAscii(cand.album) : ToLowerAscii(cand.artist);
					if (candKey.empty() || candKey != prevKey)
					{
						pick = i;
						break;
					}
				}
			}
			out.push_back(pool[pick]);
			pool.erase(pool.begin() + static_cast<std::ptrdiff_t>(pick));
		}
		return out;
	}

	std::string CleanDisplayTitle(const std::string& raw)
	{
		std::string s = StripZeroWidthAndSpaces(raw);
		s = TrimUtf8(s);
		if (s.empty()) return {};

		size_t usCnt = static_cast<size_t>(std::count(s.begin(), s.end(), '_'));
		size_t spCnt = static_cast<size_t>(std::count(s.begin(), s.end(), ' '));
		if (s.find("_-_") != std::string::npos || (usCnt >= 3 && spCnt <= 1))
		{
			for (char& c : s)
			{
				if (c == '_') c = ' ';
			}
		}

		// Strip leading website / downloader prefixes & track numbers iteratively
		static constexpr const char* kLeadPrefixes[] = {
			"[isongs.info]", "isongs.info", "isongsinfo",
			"y2meta.app", "y2meta.com", "y2mate.com", "yt1s.com",
			"x2download.app", "x2download.com", "snapsave.io",
			"savefrom.net", "snapinsta.app", "[spotify-downloader.com]",
			"spotidown.app", "[vietsub+lyrics]",
			"[asphalt 9_ legends soundtrack]", "[asphalt 9 legends soundtrack]"
		};

		for (int iter = 0; iter < 8; ++iter)
		{
			std::string before = s;
			s = StripLeadDashAndPunct(s);
			std::string low = ToLowerAscii(s);

			for (const char* pfx : kLeadPrefixes)
			{
				size_t len = std::strlen(pfx);
				if (low.rfind(pfx, 0) == 0)
				{
					s = StripLeadDashAndPunct(s.substr(len));
					low = ToLowerAscii(s);
					break;
				}
			}

			if (!s.empty() && s[0] == '[')
			{
				size_t rb = s.find(']');
				if (rb != std::string::npos)
				{
					std::string insideLow = ToLowerAscii(s.substr(1, rb - 1));
					if (ContainsSiteOrJunkTokenCI(insideLow))
					{
						s = StripLeadDashAndPunct(s.substr(rb + 1));
						continue;
					}
				}
			}

			// Special handling for movie "1-Nenokkadine 01 Who R U" -> "1-Nenokkadine - Who R U"
			if (low.rfind("1-nenokkadine ", 0) == 0)
			{
				size_t k = 14;
				while (k < s.size() && s[k] == ' ') ++k;
				size_t dStart = k;
				while (k < s.size() && std::isdigit(static_cast<unsigned char>(s[k]))) ++k;
				if (k > dStart && (k - dStart) <= 2 && k < s.size() && (s[k] == ' ' || s[k] == '-' || s[k] == '.'))
				{
					std::string rest = StripLeadDashAndPunct(s.substr(k));
					if (!rest.empty())
						s = s.substr(0, 13) + " - " + rest;
				}
			}
			else if (!IsProtectedNumericPrefix(low) && !s.empty() && std::isdigit(static_cast<unsigned char>(s[0])))
			{
				size_t d = 0;
				while (d < s.size() && std::isdigit(static_cast<unsigned char>(s[d]))) ++d;
				if (d <= 3 && d < s.size())
				{
					bool stripTrack = false;
					size_t cut = d;
					if (s[0] == '0')
					{
						if (std::isalpha(static_cast<unsigned char>(s[d])) || s[d] == ' ' || s[d] == '-' || s[d] == '.' || s[d] == ')' || s[d] == '_')
							stripTrack = true;
					}
					else if (d == 1 && s[0] == '9' && low.rfind("9why", 0) == 0)
					{
						stripTrack = true;
					}
					else if (d == 1 && s[d] == '-')
					{
						stripTrack = true;
						cut = d + 1;
					}
					else if (d <= 2)
					{
						size_t after = d;
						while (after < s.size() && s[after] == ' ') ++after;
						if (after < s.size() && (s[after] == '.' || s[after] == ')' || s[after] == '-'))
						{
							if (s[after] != '-' || after > d)
							{
								stripTrack = true;
								cut = after + 1;
							}
						}
					}
					if (stripTrack)
						s = StripLeadDashAndPunct(s.substr(cut));
				}
			}

			if (s == before) break;
		}

		// Strip bracketed/parenthesized junk, trailing -mc, and ":: Site" / "- Site" suffixes
		for (int iter = 0; iter < 6; ++iter)
		{
			std::string before = s;
			StripKnownBracketBlock(s, '[', ']');
			StripKnownBracketBlock(s, '(', ')');

			std::string low = ToLowerAscii(s);
			if (low.size() >= 12 && low.compare(low.size() - 12, 12, "-mc-ringtone") == 0)
				s.erase(s.size() - 12);
			else if (low.size() >= 3 && low.compare(low.size() - 3, 3, "-mc") == 0)
				s.erase(s.size() - 3);

			// Trim trailing separator + site tag (e.g. " :: SenSongsMp3.Co", " - Naasongs.me")
			low = ToLowerAscii(s);
			size_t dblColon = s.rfind("::");
			if (dblColon != std::string::npos && ContainsSiteOrJunkTokenCI(low.substr(dblColon)))
			{
				s = s.substr(0, dblColon);
			}
			else
			{
				size_t dashPos = s.rfind('-');
				if (dashPos != std::string::npos && ContainsSiteOrJunkTokenCI(low.substr(dashPos)))
					s = s.substr(0, dashPos);
			}

			while (!s.empty() && (s.back() == ' ' || s.back() == '-' || s.back() == '_' || s.back() == ':'))
				s.pop_back();
			s = StripLeadDashAndPunct(s);
			if (s == before) break;
		}

		// Collapse repeated spaces
		std::string collapsed;
		collapsed.reserve(s.size());
		bool prevSpace = false;
		for (char c : s)
		{
			if (c == ' ')
			{
				if (!prevSpace) collapsed.push_back(' ');
				prevSpace = true;
			}
			else
			{
				collapsed.push_back(c);
				prevSpace = false;
			}
		}
		s = TrimUtf8(collapsed);
		if (IsDigitsOrTimestampTitle(s))
			return {};
		return s;
	}

	std::string CleanDisplayArtist(const std::string& raw)
	{
		std::string s = TrimUtf8(StripZeroWidthAndSpaces(raw));
		if (s.empty()) return {};
		std::string low = ToLowerAscii(s);
		if (ContainsSiteOrJunkTokenCI(low))
			return {};
		return s;
	}
}
