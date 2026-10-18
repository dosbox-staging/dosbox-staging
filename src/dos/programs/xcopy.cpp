// SPDX-FileCopyrightText:  2026-2026 The DOSBox Staging Team
// SPDX-License-Identifier: GPL-2.0-or-later

#include "xcopy.h"

#include "misc/support.h"
#include "more_output.h"
#include "utils/ascii.h"
#include "utils/checks.h"

#include <array>

CHECK_NARROWING();

extern unsigned int result_errorcode;

static std::string path_join(const std::string& base, const std::string& path)
{
	if (base.empty()) {
		return path;
	}

	if (path.empty()) {
		return base;
	}

	return base.ends_with(DosSeparator) || path.starts_with(DosSeparator)
	             ? base + path
	             : base + DosSeparator + path;
}

static bool has_invalid_drive_spec(const std::string& path)
{
	if (path.length() < 2 || path[1] != ':') {
		// Path doesn't have a drive spec, so it can't be invalid
		return false;
	}
	const auto drive = path[0];
	return !isalpha(static_cast<unsigned char>(drive)) ||
	       !Drives[drive_index(drive)];
}

static std::optional<std::vector<DOS_DTA::Result>> find_all(
        const std::string& path, const DosFilename& spec, const FatAttributeFlags& attr)
{
	std::vector<DOS_DTA::Result> results = {};

	const auto search = path_join(path, to_string(spec));
	if (!DOS_FindFirst(search.c_str(), attr)) {
		// File not found and no more files just mean nothing matched.
		// Anything else means the directory can't be searched.
		if (dos.errorcode != DOSERR_FILE_NOT_FOUND &&
		    dos.errorcode != DOSERR_NO_MORE_FILES) {
			return std::nullopt;
		}
		return results;
	}

	const DOS_DTA dta(dos.dta());

	do {
		DOS_DTA::Result result = {};
		dta.GetResult(result);
		results.push_back(std::move(result));
	} while (DOS_FindNext());

	return results;
}

static std::string doserr_msg_get(const uint16_t error_code)
{
	switch (error_code) {
	case DOSERR_FILE_NOT_FOUND:
		return MSG_Get("PROGRAM_XCOPY_FILE_NOT_FOUND");
	case DOSERR_PATH_NOT_FOUND:
		return MSG_Get("PROGRAM_XCOPY_PATH_NOT_FOUND");
	case DOSERR_TOO_MANY_OPEN_FILES:
		return MSG_Get("PROGRAM_XCOPY_TOO_MANY_OPEN_FILES");
	case DOSERR_ACCESS_DENIED:
		return MSG_Get("PROGRAM_XCOPY_ACCESS_DENIED");
	case DOSERR_LOCK_VIOLATION:
		return MSG_Get("PROGRAM_XCOPY_LOCK_VIOLATION");
	default: return MSG_Get("PROGRAM_XCOPY_GENERAL_FAILURE");
	}
}

void XCOPY::AfterRun(const XCopyError error)
{
	WriteOut(MSG_Get("PROGRAM_XCOPY_FILES_COPIED"), copied_count);
	result_errorcode = enum_val(error);
}

void XCOPY::Run()
{
	if (HelpRequested()) {
		MoreOutputStrings output(*this);
		output.AddString(MSG_Get("PROGRAM_XCOPY_HELP_LONG"));
		output.Display();
		return;
	}

	auto error = Initialize();
	if (error != XCopyError::NoError) {
		AfterRun(error);
		return;
	}

	error = BuildSourceSnapshot();
	if (error != XCopyError::NoError) {
		AfterRun(error);
		return;
	}

	error = CopyToDestination();
	AfterRun(error);
}

XCopyError XCOPY::InitializeSource(const std::string& value)
{
	if (has_invalid_drive_spec(value)) {
		WriteErr(MSG_Get("PROGRAM_XCOPY_INVALID_DRIVE"));
		return XCopyError::Failure;
	}

	// The original XCOPY implementation rejects trailing slashes when the
	// source is not a bare drive (eg: C:\). Canonicalization makes
	// this implementation more tolerant.
	const auto canonicalized = DOS_Canonicalize(value.c_str());
	if (canonicalized.empty()) {
		WriteErr(MSG_Get("PROGRAM_XCOPY_INVALID_PATH"));
		return XCopyError::Failure;
	}

	FatAttributeFlags attr = {};
	if (canonicalized.find_last_of("?*") == std::string::npos) {
		// If there are no wildcards, source may be a folder and the
		// filespec is omitted. If it is, assume *.*.
		if (DOS_GetFileAttr(canonicalized.c_str(), &attr) && attr.directory) {
			src_path = canonicalized;
			src_spec = AllFiles;
			return XCopyError::NoError;
		}

		// The specified path is a file or does not exist. If the user
		// wants a directory (trailing slash), tell them it's invalid.
		// Using value here because canonicalization may strip slashes.
		if (value.ends_with(DosSeparator)) {
			WriteErr(MSG_Get("PROGRAM_XCOPY_INVALID_PATH"));
			return XCopyError::Failure;
		}
	}

	const auto last_sep_pos = canonicalized.rfind(DosSeparator);
	assertm(last_sep_pos != std::string::npos,
	        "Canonicalization ensures a slash is always present");

	src_path = canonicalized.substr(0, last_sep_pos);
	src_spec = parse_dos_filename(canonicalized.substr(last_sep_pos + 1));
	if (!DOS_GetFileAttr(src_path.c_str(), &attr) || !attr.directory) {
		WriteErr(MSG_Get("PROGRAM_XCOPY_INVALID_PATH"));
		return XCopyError::Failure;
	}

	return XCopyError::NoError;
}

XCopyError XCOPY::Initialize()
{
	std::string found = {};

	// TODO: support all switches
	if (cmd->FindStringBegin("/", found)) {
		// found does not contain the leading /, the message key does
		WriteErr(MSG_Get("PROGRAM_XCOPY_INVALID_SWITCH"), found.c_str());
		return XCopyError::Failure;
	}

	const auto args = cmd->GetArguments();
	if (args.size() == 0 || args.size() > 2) {
		WriteErr(MSG_Get("PROGRAM_XCOPY_INVALID_PARAM_NUM"));
		return XCopyError::Failure;
	}

	return InitializeSource(args[0]);
}

XCopyError XCOPY::BuildSourceSnapshot()
{
	static constexpr auto FileAttributes = FatAttributeFlags::Archive |
	                                       FatAttributeFlags::ReadOnly;

	const auto original_dta_ptr = dos.dta();
	dos.dta(dos.tables.tempdta);

	const auto maybe_files = find_all(src_path, src_spec, FileAttributes);

	if (!maybe_files) {
		WriteErr(doserr_msg_get(dos.errorcode), src_path.c_str());
		dos.dta(original_dta_ptr);
		return XCopyError::Failure;
	}

	src_snapshot = *maybe_files;

	dos.dta(original_dta_ptr);

	if (src_snapshot.empty()) {
		WriteOut(MSG_Get("PROGRAM_XCOPY_FILE_NOT_FOUND"),
		         to_string(src_spec).c_str());
		return XCopyError::FileNotFound;
	}

	// Inform the user we found something
	WriteOut(MSG_Get("PROGRAM_XCOPY_READING_SOURCE"));
	return XCopyError::NoError;
}

XCopyError XCOPY::CopyFile(const uint16_t source_handle,
                           const uint16_t dest_handle, const char* filename)
{
	static constexpr uint16_t CopyBufferSize = 0x8000;
	std::array<uint8_t, CopyBufferSize> buf  = {};
	bool eof                                 = false;

	while (!eof) {
		// Interrupt the cycle safely when shutting down
		if (DOSBOX_IsShutdownRequested()) {
			LOG_WARNING("XCOPY: shutdown requested, aborting copy loop");
			return XCopyError::Interrupted;
		}

		uint16_t bytes_read = CopyBufferSize;
		if (!DOS_ReadFile(source_handle, buf.data(), &bytes_read)) {
			WriteErr(doserr_msg_get(dos.errorcode), filename);
			return XCopyError::Failure;
		}

		if (bytes_read != CopyBufferSize) {
			// Last loop
			eof = true;
		}

		uint16_t bytes_written = bytes_read;
		if (!DOS_WriteFile(dest_handle, buf.data(), &bytes_written)) {
			WriteErr(doserr_msg_get(dos.errorcode), filename);
			return XCopyError::Failure;
		}

		if (bytes_read != bytes_written) {
			WriteErr(MSG_Get("PROGRAM_XCOPY_INSUFFICIENT_DISK_SPACE"),
			         filename);
			return XCopyError::Failure;
		}
	}

	return XCopyError::NoError;
}

std::optional<char> XCOPY::PromptForLetter(const std::string& allowed,
                                           const bool cr_confirms)
{
	char selected         = '\0';
	bool requires_confirm = cr_confirms;

	do {
		uint8_t answer = 0;
		uint16_t count = 1;

		if (DOSBOX_IsShutdownRequested()) {
			LOG_INFO("XCOPY: shutdown requested, aborting user prompt loop");
			return {};
		}

		if (!DOS_ReadFile(STDIN, &answer, &count) || count == 0) {
			LOG_ERR("XCOPY: broken stdin, aborting user prompt loop");
			return {};
		}

		// cr_confirms is used to request the user to confirm their
		// selection with a CR (produced by the Enter key). If false the
		// loop ends immediately on any valid char.
		requires_confirm = cr_confirms &&
		                   answer != Ascii::ControlCode::CarriageReturn;

		const auto letter = static_cast<char>(tolower(answer));
		if (allowed.contains(letter)) {
			WriteOut(selected ? "\b%c" : "%c", answer);
			selected = letter;
		}
	} while (!selected || requires_confirm);

	WriteOut("\n");

	return selected;
}

XCopyError XCOPY::CopyToDestination()
{
	if (DOS_Canonicalize(CurrentDirectory) == src_path) {
		// The original XCOPY implementation doesn't produce an error
		// in this case.
		WriteErr(MSG_Get("PROGRAM_XCOPY_COPY_ONTO_ITSELF"));
		return XCopyError::NoError;
	}

	// We always overwrite if we are ran from a batch file
	bool overwrite_all = !IsInvokedInteractively();

	for (const DOS_DTA::Result& file : src_snapshot) {
		const auto from_path = path_join(src_path, file.name);
		uint16_t from_handle = {};
		if (!DOS_OpenFile(from_path.c_str(), OPEN_READ, &from_handle)) {
			WriteErr(doserr_msg_get(dos.errorcode), file.name.c_str());
			return XCopyError::Failure;
		}

		const auto to_path = file.name;
		if (!overwrite_all && DOS_FileExists(to_path.c_str())) {
			// Ask the user what to do if the file already exists
			WriteErr(MSG_Get("PROGRAM_XCOPY_OVERWRITE_PROMPT"),
			         to_path.c_str());

			const auto maybe_letter = PromptForLetter("yna", true);
			if (!maybe_letter) {
				// Prompt aborted
				DOS_CloseFile(from_handle);
				return XCopyError::Failure;
			}

			overwrite_all = maybe_letter == 'a';
			if (maybe_letter == 'n') {
				DOS_CloseFile(from_handle);
				continue;
			}
		} else {
			WriteOut("%s\n", file.name.c_str());
		}

		uint16_t to_handle = {};
		if (!DOS_CreateFile(to_path.c_str(),
		                    FatAttributeFlags::Archive,
		                    &to_handle)) {
			// Without this exception it'll print "File not found",
			// which would be strange for a file we tried to create.
			const auto msg = dos.errorcode == DOSERR_FILE_NOT_FOUND
			                       ? MSG_Get("PROGRAM_XCOPY_FILE_CREATION_ERROR")
			                       : doserr_msg_get(dos.errorcode);
			WriteErr(msg, file.name.c_str());
			DOS_CloseFile(from_handle);
			return XCopyError::Failure;
		}

		const auto error = CopyFile(from_handle, to_handle, file.name.c_str());

		if (error == XCopyError::NoError) {
			DOS_SetFileDate(to_handle, file.time, file.date);
		}

		DOS_CloseFile(from_handle);
		DOS_CloseFile(to_handle);

		if (error != XCopyError::NoError) {
			// Try deleting partial destination
			DOS_UnlinkFile(to_path.c_str());
			return error;
		}

		++copied_count;
	}

	return XCopyError::NoError;
}

void XCOPY::AddMessages()
{
	MSG_Add("PROGRAM_XCOPY_INVALID_PARAM_NUM", "Invalid number of parameters\n");

	MSG_Add("PROGRAM_XCOPY_INVALID_SWITCH", "Invalid switch - /%s\n");

	MSG_Add("PROGRAM_XCOPY_INVALID_PATH", "Invalid path\n");

	MSG_Add("PROGRAM_XCOPY_INVALID_DRIVE", "Invalid drive specification\n");

	MSG_Add("PROGRAM_XCOPY_FILE_NOT_FOUND", "File not found - %s\n");

	MSG_Add("PROGRAM_XCOPY_PATH_NOT_FOUND", "Path not found - %s\n");

	MSG_Add("PROGRAM_XCOPY_FILE_CREATION_ERROR", "File creation error\n");

	MSG_Add("PROGRAM_XCOPY_TOO_MANY_OPEN_FILES", "Too many open files\n");

	MSG_Add("PROGRAM_XCOPY_LOCK_VIOLATION", "Lock violation - %s\n");

	MSG_Add("PROGRAM_XCOPY_ACCESS_DENIED", "Access denied - %s\n");

	MSG_Add("PROGRAM_XCOPY_GENERAL_FAILURE", "General failure - %s\n");

	MSG_Add("PROGRAM_XCOPY_INSUFFICIENT_DISK_SPACE", "Insufficient disk space\n");

	MSG_Add("PROGRAM_XCOPY_COPY_ONTO_ITSELF",
	        "File cannot be copied onto itself\n");

	MSG_Add("PROGRAM_XCOPY_READING_SOURCE", "Reading source file(s)...\n");

	MSG_Add("PROGRAM_XCOPY_OVERWRITE_PROMPT", "Overwrite %s (Yes/No/All)?");

	MSG_Add("PROGRAM_XCOPY_FILES_COPIED", "%9d File(s) copied\n");

	MSG_Add("PROGRAM_XCOPY_HELP", "Copy files and directory trees.\n");

	MSG_Add("PROGRAM_XCOPY_HELP_LONG",
	        "Copies files (except hidden and system files) and directory trees.\n"
	        "\n"
	        "Usage:\n"
	        "  [color=light-green]xcopy[reset] [color=white]SOURCE[reset] [[color=light-cyan]DESTINATION[reset]] [/a|/m] [/d:[color=light-cyan]DATE[reset]] [/p] [/s|/e] [/v] [/w] [/y|/-y]\n"
	        "\n"
	        "Parameters:\n"
	        "  [color=white]SOURCE[reset]       the file or files to copy\n"
	        "  [color=light-cyan]DESTINATION[reset]  the location and/or name of the new files; current working \n"
	        "               directory if omitted\n"
	        "  /a           copy only files with the archive attribute set\n"
	        "  /m           same as /a, but clear the archive attribute in the source files\n"
	        "  /d:[color=light-cyan]DATE[reset]      copy only files changed on or after [color=light-cyan]DATE[reset]\n"
	        "  /p           prompt before creating each destination file\n"
	        "  /s           copy entire source tree, except empty directories\n"
	        "  /e           copy entire source tree, including empty directories\n"
	        "  /v           verify each new file as it is written\n"
	        "  /w           prompt to press a key before copying starts\n"
	        "  /y           overwrite existing destination files without prompting for\n"
	        "               confirmation\n"
	        "  /-y          prompt for confirmation before overwriting an existing\n"
	        "               destination file\n"
	        "\n"
	        "Notes:\n"
	        "  - The COPYCMD environment variable can be preset to /y or /-y. Either can\n"
	        "    be overridden by giving the opposite switch on the command line.\n"
	        "\n"
	        "  - [color=light-cyan]DATE[reset] takes a two- or four-digit year, with the day and month in the\n"
	        "    order your country setting uses. Two-digit years 80 to 99 mean 1980 to\n"
	        "    1999 and 00 to 79 mean 2000 to 2079; allowed four-digit years are in the\n"
	        "    range from 1980 to 2099.\n"
	        "\n"
	        "  - Copies are always created with the archive attribute set. The read-only,\n"
	        "    hidden and system attributes are not carried over.\n"
	        "\n"
	        "Examples:\n"
	        "  [color=light-green]xcopy[reset] [color=white]a:[reset] [color=light-cyan]b:[reset] /e\n"
	        "  [color=light-green]xcopy[reset] [color=white]..\\*.*[reset] /d:[color=light-cyan]01-01-93[reset]");
}