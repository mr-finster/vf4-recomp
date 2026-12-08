// A file written beside the old one, flushed to the disk, then swapped in, as VF1-VF3 Recomp's save_blob and
// replace_file: a crash or a full disk mid-save leaves the previous file whole. std::filesystem::rename replaces an
// existing file on Windows too, where the C library's rename() fails if the file is there (every save after the
// first was left in its .tmp).
#pragma once

#include <cstdio>
#include <filesystem>
#include <string>
#include <system_error>

#ifdef _WIN32
#include <io.h>
#else
#include <unistd.h>
#endif

// f: tmp, open for writing, all written. Closes f; true if path now holds what was written.
inline bool close_and_replace(FILE *f, const std::string &tmp, const std::string &path)
{
	bool ok = fflush(f) == 0 && !ferror(f);
#ifdef _WIN32
	ok = ok && _commit(_fileno(f)) == 0;
#else
	ok = ok && fsync(fileno(f)) == 0;
#endif
	ok = fclose(f) == 0 && ok;
	std::error_code ec;
	if (ok)
	{
		std::filesystem::rename(tmp, path, ec);
		ok = !ec;
	}
	if (!ok)
	{
		std::filesystem::remove(tmp, ec);
		fprintf(stderr, "couldn't save %s\n", path.c_str());
	}
	return ok;
}
