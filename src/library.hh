#pragma once

#include <cstdint>
#include <map>
#include <string>
#include <vector>

namespace pmp
{
	enum class AudioFormat
	{
		Unknown = 0,
		Mp3,
		Flac,
		Wav,
		Ogg,
		M4a
	};

	struct TrackInfo
	{
		std::wstring path;
		std::string relPathUtf8;  // Relative to plugins\PhoneMusic\, used for persistent Liked/custom playlists
		std::string filenameUtf8;
		std::string folder;       // Subfolder name (e.g. "Telugu", "Foreign", "Phonk", "General")
		std::string title;        // Display title (UTF-8)
		std::string artist;       // Artist if known (UTF-8)
		std::string album;        // Album / movie for anti-clump shuffle
		AudioFormat format = AudioFormat::Unknown;
		const char* formatTag = "UNK";
		double durationSec = 0.0;
	};

	// Ensures plugins\PhoneMusic\, playlists\, and PUT-YOUR-SONGS-HERE.txt exist cleanly.
	// Creates My_Playlist\ ONLY if no user subfolders exist yet (zero language/folder lock-in!).
	void EnsureDefaultMusicFolders(const std::wstring& musicRoot);

	struct LibraryScanResult
	{
		std::vector<TrackInfo> tracks;
		std::vector<std::string> folderNames; // Discovered user folders sorted alphabetically
		size_t skippedIncompatible = 0;
	};

	LibraryScanResult ScanMusicLibrary(const std::wstring& musicRoot);

	// Custom persistent playlists (including "Liked") stored in plugins\PhoneMusic\playlists\*.txt
	using CustomPlaylistMap = std::map<std::string, std::vector<std::string>>; // name -> ordered relPathUtf8 list
	CustomPlaylistMap LoadCustomPlaylists(const std::wstring& musicRoot);
	bool SaveCustomPlaylist(const std::wstring& musicRoot, const std::string& name, const std::vector<std::string>& relPaths);
	std::string SanitizePlaylistName(const std::string& raw);

	// Anti-clump Fisher-Yates shuffle over indices into tracks (avoids back-to-back same artist/album).
	std::vector<size_t> BuildShuffledIndices(const std::vector<TrackInfo>& tracks, const std::vector<size_t>& subsetIndices, uint32_t seed);

	// Normalizes track/tag titles cleanly by stripping site prefixes, track numbers, and bitrate tags.
	std::string CleanDisplayTitle(const std::string& raw);
	std::string CleanDisplayArtist(const std::string& raw);

	// Helper to validate container header before passing to decoders.
	AudioFormat DetectAndValidateAudioFile(const std::wstring& path);
}
