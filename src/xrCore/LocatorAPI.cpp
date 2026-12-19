// LocatorAPI.cpp: implementation of the CLocatorAPI class.
//
//////////////////////////////////////////////////////////////////////

#include "stdafx.h"
#ifdef XR_PLATFORM_APPLE
#include "Platform/XrMemStats.h"
#endif
#pragma hdrstop

#ifndef XR_PLATFORM_APPLE
#pragma warning(disable:4995)
#include <direct.h>
#include <fcntl.h>
#include <sys\stat.h>
#define _SILENCE_EXPERIMENTAL_FILESYSTEM_DEPRECATION_WARNING
#include <experimental\filesystem>
#pragma warning(default:4995)
#endif

#include "FS_internal.h"
#include "stream_reader.h"
#include "file_stream_reader.h"
#include "profiler.h" // Anomaly Coop: PROF_EVENT in r_open_impl (b73 gets it from its stdafx.h)

const u32 BIG_FILE_READER_WINDOW_SIZE = 1024 * 1024;

//typedef void DUMMY_STUFF (const void*,const u32&,void*);
//XRCORE_API DUMMY_STUFF *g_temporary_stuff = 0;

#ifndef XR_PLATFORM_APPLE
# pragma warning(push)
# pragma warning(disable:4995)
# include <malloc.h>
# pragma warning(pop)
#endif

CLocatorAPI* xr_FS = NULL;

#ifdef _EDITOR
# define FSLTX "fs.ltx"
#else
# define FSLTX "fsgame.ltx"
#endif

#ifdef XR_PLATFORM_APPLE
#include <dirent.h>
#include <algorithm>
// Virtual form ('\\' separators) of the directory that holds fsgame.ltx.
static std::string fsRoot;
// file::vfs of a file that is registered below a virtual folder but read from a real folder (mod files, CLocatorAPI::mount_mod)
static const u32 VFS_MOUNTED = 0xfffffffe;
static inline bool vfs_is_archive(u32 vfs) { return vfs != 0xffffffff && vfs != VFS_MOUNTED; }
// Archive entries up to this size are pread() into a heap buffer; larger ones get a bounded mmap window.
static const u32 PACK_MMAP_THRESHOLD = 256 * 1024;
#else
std::experimental::filesystem::path fsRoot;
#endif


struct _open_file
{
	union
	{
		IReader* _reader;
		CStreamReader* _stream_reader;
	};

	shared_str _fn;
	u32 _used;
};

template <typename T>
struct eq_pointer;

template <>
struct eq_pointer<IReader>
{
	IReader* _val;

	eq_pointer(IReader* p) : _val(p)
	{
	}

	bool operator ()(_open_file& itm)
	{
		return (_val == itm._reader);
	}
};

template <>
struct eq_pointer<CStreamReader>
{
	CStreamReader* _val;

	eq_pointer(CStreamReader* p) : _val(p)
	{
	}

	bool operator ()(_open_file& itm)
	{
		return (_val == itm._stream_reader);
	}
};

struct eq_fname_free
{
	shared_str _val;
	eq_fname_free(shared_str s) { _val = s; }

	bool operator ()(_open_file& itm)
	{
		return (_val == itm._fn && itm._reader == NULL);
	}
};

struct eq_fname_check
{
	shared_str _val;
	eq_fname_check(shared_str s) { _val = s; }

	bool operator ()(_open_file& itm)
	{
		return (_val == itm._fn && itm._reader != NULL);
	}
};

XRCORE_API xr_vector<_open_file> g_open_files;

void _check_open_file(const shared_str& _fname)
{
	xr_vector<_open_file>::iterator it = std::find_if(g_open_files.begin(), g_open_files.end(), eq_fname_check(_fname));
	if (it != g_open_files.end())
		Log("file opened at least twice", _fname.c_str());
}

_open_file& find_free_item(const shared_str& _fname)
{
	xr_vector<_open_file>::iterator it = std::find_if(g_open_files.begin(), g_open_files.end(), eq_fname_free(_fname));
	if (it == g_open_files.end())
	{
		g_open_files.resize(g_open_files.size() + 1);
		_open_file& _of = g_open_files.back();
		_of._fn = _fname;
		_of._used = 0;
		return _of;
	}
	return *it;
}

void setup_reader(CStreamReader* _r, _open_file& _of)
{
	_of._stream_reader = _r;
}

void setup_reader(IReader* _r, _open_file& _of)
{
	_of._reader = _r;
}

// Anomaly Coop: the file set (m_files) and the open-file list are used by the main thread and the game
// thread of the MT build at the same time. A change notification makes the next lookup in either thread
// rescan the set (erase + re-add); without a real lock a lookup in the other thread misses files that exist
// (FATAL "CXml::Load ... ui\\ui_coop_core.xml" on a co-op client). One recursive lock for all of it.
static xrCriticalSection& fs_files_lock()
{
	static xrCriticalSection* cs = new xrCriticalSection(); // never destroyed: FS is used during shutdown
	return *cs;
}
#define FS_FILES_GUARD xrCriticalSectionGuard fs_files_guard_(fs_files_lock()) // Anomaly Coop

template <typename T>
void _register_open_file(T* _r, LPCSTR _fname)
{
	FS_FILES_GUARD; // Anomaly Coop: was a local critical section (no protection)

	shared_str f = _fname;
	_check_open_file(f);

	_open_file& _of = find_free_item(_fname);
	setup_reader(_r, _of);
	_of._used += 1;
}

template <typename T>
void _unregister_open_file(T* _r)
{
	FS_FILES_GUARD; // Anomaly Coop: was a local critical section (no protection)

	xr_vector<_open_file>::iterator it = std::find_if(g_open_files.begin(), g_open_files.end(), eq_pointer<T>(_r));
	VERIFY(it != g_open_files.end());
	_open_file& _of = *it;
	_of._reader = NULL;
}

XRCORE_API void _dump_open_files(int mode)
{
	xr_vector<_open_file>::iterator it = g_open_files.begin();
	xr_vector<_open_file>::iterator it_e = g_open_files.end();

	bool bShow = false;
	if (mode == 1)
	{
		for (; it != it_e; ++it)
		{
			_open_file& _of = *it;
			if (_of._reader != NULL)
			{
				if (!bShow)
					Log("----opened files");

				bShow = true;
				Msg("[%d] fname:%s", _of._used, _of._fn.c_str());
			}
		}
	}
	else
	{
		Log("----un-used");
		for (it = g_open_files.begin(); it != it_e; ++it)
		{
			_open_file& _of = *it;
			if (_of._reader == NULL)
				Msg("[%d] fname:%s", _of._used, _of._fn.c_str());
		}
	}
	if (bShow)
		Log("----total count=", g_open_files.size());
}

CLocatorAPI::CLocatorAPI()
#ifdef PROFILE_CRITICAL_SECTIONS
    :m_auth_lock(MUTEX_PROFILE_ID(CLocatorAPI::m_auth_lock))
#endif // PROFILE_CRITICAL_SECTIONS
{
	m_Flags.zero();
	// get page size
#ifdef XR_PLATFORM_APPLE
	dwAllocGranularity = (u32)getpagesize(); // 16 KB on Apple silicon
#else
	SYSTEM_INFO sys_inf;
	GetSystemInfo(&sys_inf);
	dwAllocGranularity = sys_inf.dwAllocationGranularity;
#endif
	m_iLockRescan = 0;
	dwOpenCounter = 0;
}

CLocatorAPI::~CLocatorAPI()
{
	VERIFY(0 == m_iLockRescan);
	_dump_open_files(1);
}

void CLocatorAPI::Register(LPCSTR name, u32 vfs, u32 crc, u32 ptr, u32 size_real, u32 size_compressed, u32 modif)
{
	FS_FILES_GUARD;
	//Msg("Register[%d] [%s]",vfs,name);
	// string256 on Windows; absolute roots on Apple platforms (iOS sandbox containers) are much longer
	string_path temp_file_name;
	xr_strcpy(temp_file_name, sizeof(temp_file_name), name);
	xr_strlwr(temp_file_name);

	// Register file
	file desc;
	// desc.name = xr_strlwr(xr_strdup(name));
	desc.name = temp_file_name;
	desc.vfs = vfs;
	desc.crc = crc;
	desc.ptr = ptr;
	desc.size_real = size_real;
	desc.size_compressed = size_compressed;
	desc.modif = modif & (~u32(0x3));
	// Msg("registering file %s - %d", name, size_real);
	// if file already exist - update info
	files_it I = m_files.find(desc);
	if (I != m_files.end())
	{
		//. Msg("-- file already scanned [%s]", I->name);
		desc.name = I->name;

		// sad but true, performance option
		// correct way is to erase and then insert new record:
		const_cast<file&>(*I) = desc;
		return;
	}
	else
	{
		desc.name = xr_strdup(desc.name);
	}

	// otherwise insert file
	m_files.insert(desc);

	// Try to register folder(s)
	string_path temp;
	xr_strcpy(temp, sizeof(temp), desc.name);
	string_path path;
	string_path folder;
	u32 vfs_id = vfs;
	while (temp[0] && temp[1])
	{
		_splitpath(temp, path, folder, 0, 0);
		xr_strcat(path, folder);
		if (!exist(path))
		{
			desc.name = xr_strdup(path);
			desc.vfs = vfs_id;
			desc.ptr = 0;
			desc.size_real = 0;
			desc.size_compressed = 0;
			desc.modif = u32(-1);
			std::pair<files_it, bool> I = m_files.insert(desc);

			R_ASSERT(I.second);
		}
		xr_strcpy(temp, sizeof(temp), path);
		if (xr_strlen(temp)) temp[xr_strlen(temp) - 1] = 0;
		vfs_id = 0xffffffff;
	}
}

#ifdef XR_PLATFORM_APPLE
// Finds chunk 'ID' in the archive's chunk directory with pread() and returns its (decompressed) contents.
static IReader* open_chunk_fd(int fd, u32 ID)
{
	off_t pos = 0;
	while (true)
	{
		u32 dwType, dwSize;
		if (pread(fd, &dwType, 4, pos) != 4) return NULL;
		pos += 4;
		if (pread(fd, &dwSize, 4, pos) != 4) return NULL;
		pos += 4;

		if ((dwType & (~CFS_CompressMark)) == ID)
		{
			u8* src_data = xr_alloc<u8>(dwSize);
			ssize_t got = pread(fd, src_data, dwSize, pos);
			if (got != (ssize_t)dwSize)
			{
				xr_free(src_data);
				return NULL;
			}
			if (dwType & CFS_CompressMark)
			{
				BYTE* dest;
				unsigned dest_sz;
				_decompressLZ(&dest, &dest_sz, src_data, dwSize);
				xr_free(src_data);
				return xr_new<CTempReader>(dest, dest_sz, 0);
			}
			return xr_new<CTempReader>(src_data, dwSize, 0);
		}
		pos += dwSize;
	}
	return 0;
}
#endif // XR_PLATFORM_APPLE

#ifndef XR_PLATFORM_APPLE
IReader* open_chunk(void* ptr, u32 ID)
{
	BOOL res;
	u32 dwType, dwSize;
	DWORD read_byte;
	u32 pt = SetFilePointer(ptr, 0, 0, FILE_BEGIN);
	VERIFY(pt != INVALID_SET_FILE_POINTER);
	while (true)
	{
		res = ReadFile(ptr, &dwType, 4, &read_byte, 0);
		if (read_byte == 0)
			return NULL;
		//. VERIFY(res&&(read_byte==4));

		res = ReadFile(ptr, &dwSize, 4, &read_byte, 0);
		if (read_byte == 0)
			return NULL;
		//. VERIFY(res&&(read_byte==4));

		if ((dwType & (~CFS_CompressMark)) == ID)
		{
			u8* src_data = xr_alloc<u8>(dwSize);
			res = ReadFile(ptr, src_data, dwSize, &read_byte, 0);
			VERIFY(res && (read_byte == dwSize));
			if (dwType & CFS_CompressMark)
			{
				BYTE* dest;
				unsigned dest_sz;
				// if (g_temporary_stuff)
				// g_temporary_stuff (src_data,dwSize,src_data);
				_decompressLZ(&dest, &dest_sz, src_data, dwSize);
				xr_free(src_data);
				return xr_new<CTempReader>(dest, dest_sz, 0);
			}
			else
			{
				return xr_new<CTempReader>(src_data, dwSize, 0);
			}
		}
		else
		{
			pt = SetFilePointer(ptr, dwSize, 0, FILE_CURRENT);
			if (pt == INVALID_SET_FILE_POINTER) return 0;
		}
	}
	return 0;
};
#endif // !XR_PLATFORM_APPLE


void CLocatorAPI::LoadArchive(archive& A, LPCSTR entrypoint)
{
	FS_FILES_GUARD; // Anomaly Coop
	// Create base path
	string_path fs_entry_point;
	fs_entry_point[0] = 0;
	if (A.header)
	{
		shared_str read_path = A.header->r_string("header", "entry_point");
		if (0 == stricmp(read_path.c_str(), "gamedata"))
		{
			read_path = "$fs_root$";
			PathPairIt P = pathes.find(read_path.c_str());
			if (P != pathes.end())
			{
				FS_Path* root = P->second;
				// R_ASSERT3 (root, "path not found ", read_path.c_str());
				xr_strcpy(fs_entry_point, sizeof(fs_entry_point), root->m_Path);
			}
			xr_strcat(fs_entry_point, "gamedata\\");
		}
		else
		{
			string256 alias_name;
			alias_name[0] = 0;
			R_ASSERT2(*read_path.c_str() == '$', read_path.c_str());

			int count = sscanf(read_path.c_str(), "%[^\\]s", alias_name);
			R_ASSERT2(count == 1, read_path.c_str());

			PathPairIt P = pathes.find(alias_name);

			if (P != pathes.end())
			{
				FS_Path* root = P->second;
				// R_ASSERT3 (root, "path not found ", alias_name);
				xr_strcpy(fs_entry_point, sizeof(fs_entry_point), root->m_Path);
			}
			xr_strcat(fs_entry_point, sizeof(fs_entry_point), read_path.c_str() + xr_strlen(alias_name) + 1);
		}
	}
	else
	{
		R_ASSERT2(0, "unsupported");
		xr_strcpy(fs_entry_point, sizeof(fs_entry_point), A.path.c_str());
		if (strext(fs_entry_point))
			*strext(fs_entry_point) = 0;
	}
	if (entrypoint)
		xr_strcpy(fs_entry_point, sizeof(fs_entry_point), entrypoint);


	// DUMMY_STUFF *g_temporary_stuff_subst = NULL;
	//
	// if(strstr(A.path.c_str(),".xdb"))
	// {
	// g_temporary_stuff_subst = g_temporary_stuff;
	// g_temporary_stuff = NULL;
	// }

	// Read FileSystem
	A.open();
#ifdef XR_PLATFORM_APPLE
	IReader* hdr = open_chunk_fd(A.fd(), 1);
#else
	IReader* hdr = open_chunk(A.hSrcFile, 1);
#endif
	R_ASSERT(hdr);
	RStringVec fv;
	while (!hdr->eof())
	{
		string_path name, full;
		string1024 buffer_start;
		u16 buffer_size = hdr->r_u16();
		VERIFY(buffer_size < sizeof(name) + 4 * sizeof(u32));
		VERIFY(buffer_size < sizeof(buffer_start));
		u8* buffer = (u8*)&*buffer_start;
		hdr->r(buffer, buffer_size);

		u32 size_real = *(u32*)buffer;
		buffer += sizeof(size_real);

		u32 size_compr = *(u32*)buffer;
		buffer += sizeof(size_compr);

		u32 crc = *(u32*)buffer;
		buffer += sizeof(crc);

		u32 name_length = buffer_size - 4 * sizeof(u32);
		Memory.mem_copy(name, buffer, name_length);
		name[name_length] = 0;
		buffer += buffer_size - 4 * sizeof(u32);

		u32 ptr = *(u32*)buffer;
		buffer += sizeof(ptr);

		strconcat(sizeof(full), full, fs_entry_point, name);

		Register(full, A.vfs_idx, crc, ptr, size_real, size_compr, 0);
	}
	hdr->close();

	// if(g_temporary_stuff_subst)
	// g_temporary_stuff = g_temporary_stuff_subst;
}

#ifdef XR_PLATFORM_APPLE
void CLocatorAPI::archive::open()
{
	// Open the file. It stays open (one descriptor per mounted archive); content is read on demand.
	if (hSrcFile)
		return;

	int fd = ::open(xr_native_path(*path), O_RDONLY);
	R_ASSERT3(fd >= 0, "cannot open archive", *path);
	struct stat st;
	R_ASSERT(fstat(fd, &st) == 0);
	size = (u32)st.st_size;
	R_ASSERT(size > 0);
	hSrcFile = (void*)(intptr_t)(fd + 1);
	hSrcMap = NULL;
}

void CLocatorAPI::archive::close()
{
	if (hSrcFile)
		::close(fd());
	hSrcFile = NULL;
	hSrcMap = NULL;
}
#else
void CLocatorAPI::archive::open()
{
	// Open the file
	if (hSrcFile && hSrcMap)
		return;

	hSrcFile = CreateFile(*path, GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE, 0, OPEN_EXISTING, 0, 0);
	R_ASSERT(hSrcFile != INVALID_HANDLE_VALUE);
	hSrcMap = CreateFileMapping(hSrcFile, 0, PAGE_READONLY, 0, 0, 0);
	R_ASSERT(hSrcMap != INVALID_HANDLE_VALUE);
	size = GetFileSize(hSrcFile, 0);
	R_ASSERT(size > 0);
}

void CLocatorAPI::archive::close()
{
	CloseHandle(hSrcMap);
	hSrcMap = NULL;
	CloseHandle(hSrcFile);
	hSrcFile = NULL;
}
#endif // XR_PLATFORM_APPLE

void CLocatorAPI::ProcessArchive(LPCSTR _path)
{
	FS_FILES_GUARD; // Anomaly Coop
	// find existing archive
	shared_str path = _path;

	for (archives_it it = m_archives.begin(); it != m_archives.end(); ++it)
		if (it->path == path)
			return;

	m_archives.push_back(archive());
	archive& A = m_archives.back();
	A.vfs_idx = m_archives.size() - 1;
	A.path = path;

	A.open();

	// Read header
	BOOL bProcessArchiveLoading = TRUE;

	// DUMMY_STUFF *g_temporary_stuff_subst = NULL;
	// g_temporary_stuff_subst = g_temporary_stuff;
	// g_temporary_stuff = NULL;

#ifdef XR_PLATFORM_APPLE
	IReader* hdr = open_chunk_fd(A.fd(), CFS_HeaderChunkID);
#else
	IReader* hdr = open_chunk(A.hSrcFile, CFS_HeaderChunkID);
#endif
	if (hdr)
	{
		A.header = xr_new<CInifile>(hdr, "archive_header");
		hdr->close();
		bProcessArchiveLoading = A.header->r_bool("header", "auto_load");
	}
	// g_temporary_stuff = g_temporary_stuff_subst;

	if (bProcessArchiveLoading || strstr(Core.Params, "-auto_load_arch"))
		LoadArchive(A);
	else
		A.close();
}

void CLocatorAPI::unload_archive(CLocatorAPI::archive& A)
{
	FS_FILES_GUARD;
	files_it I = m_files.begin();
	for (; I != m_files.end(); ++I)
	{
		const file& entry = *I;
		if (entry.vfs == A.vfs_idx)
		{
#ifndef MASTER_GOLD
            Msg("unregistering file [%s]", I->name);
#endif // #ifndef MASTER_GOLD
			char* str = LPSTR(I->name);
			xr_free(str);
			m_files.erase(I);
			break;
		}
	}
	A.close();
}

void CLocatorAPI::get_stats(registry_stats& out) const
{
	FS_FILES_GUARD;
	out.entries = m_files.size();
	out.folders = out.loose_files = out.archived_files = 0;
	out.per_archive.assign(m_archives.size(), 0);
	for (const file& entry : m_files)
	{
		const size_t len = xr_strlen(entry.name);
		if (len && entry.name[len - 1] == '\\')
		{
			++out.folders;
			continue;
		}
#ifdef XR_PLATFORM_APPLE
		if (!vfs_is_archive(entry.vfs))
#else
		if (entry.vfs == 0xffffffff)
#endif
			++out.loose_files;
		else
		{
			++out.archived_files;
			if (entry.vfs < out.per_archive.size())
				++out.per_archive[entry.vfs];
		}
	}
}

bool CLocatorAPI::load_all_unloaded_archives()
{
	FS_FILES_GUARD; // Anomaly Coop
	archives_it it = m_archives.begin();
	archives_it it_e = m_archives.end();
	bool res = false;
	for (; it != it_e; ++it)
	{
		archive& A = *it;
		if (A.hSrcFile == NULL)
		{
			LoadArchive(A);
			res = true;
		}
	}
	return res;
}


void CLocatorAPI::ProcessOne(LPCSTR path, const _finddata_t& entry)
{
	string_path N;
	xr_strcpy(N, sizeof(N), path);
	xr_strcat(N, entry.name);
	xr_strlwr(N);

	if (entry.attrib & _A_HIDDEN) return;

	if (entry.attrib & _A_SUBDIR)
	{
		if (bNoRecurse) return;
		if (0 == xr_strcmp(entry.name, ".")) return;
		if (0 == xr_strcmp(entry.name, "..")) return;
		xr_strcat(N, "\\");
		Register(N, 0xffffffff, 0, 0, entry.size, entry.size, (u32)entry.time_write);
		Recurse(N);
	}
	else
	{
		if (strext(N) && (0 == strncmp(strext(N), ".db", 3) || 0 == strncmp(strext(N), ".xdb", 4)))
			ProcessArchive(N);
		else
			Register(N, 0xffffffff, 0, 0, entry.size, entry.size, (u32)entry.time_write);
	}
}

IC bool pred_str_ff(const _finddata_t& x, const _finddata_t& y)
{
	return xr_strcmp(x.name, y.name) < 0;
}


bool ignore_name(const char* _name)
{
	// ignore windows hidden thumbs.db
	if (0 == strcmp(_name, "Thumbs.db"))
		return true;
	if (0 == strcmp(_name, ".DS_Store"))
		return true;

	// ignore processing ".svn" folders
	return (_name[0] == '.' && _name[1] == 's' && _name[2] == 'v' && _name[3] == 'n' && _name[4] == 0);
}

// we need to check for file existance
// because Unicode file names can
// be interpolated by FindNextFile()

#ifdef XR_PLATFORM_APPLE
bool ignore_path(const char* _path)
{
	return access(xr_native_path(_path), F_OK) != 0;
}
#else
bool ignore_path(const char* _path)
{
	HANDLE h = CreateFile(_path, 0, 0, NULL, OPEN_EXISTING,
	                      FILE_ATTRIBUTE_READONLY | FILE_FLAG_NO_BUFFERING, NULL);

	if (h != INVALID_HANDLE_VALUE)
	{
		CloseHandle(h);
		return false;
	}
	else
		return true;
}
#endif

bool CLocatorAPI::Recurse(const char* path)
{
	FS_FILES_GUARD; // Anomaly Coop
	string_path scanPath;
	xr_strcpy(scanPath, sizeof(scanPath), path);
	xr_strcat(scanPath, ".xrignore");
	struct stat buffer;
	if (!xr_stat(scanPath, &buffer))
		return true;
	xr_strcpy(scanPath, sizeof(scanPath), path);
	xr_strcat(scanPath, "*.*");
	_finddata_t findData;
	intptr_t handle = _findfirst(scanPath, &findData);
	if (handle == -1)
		return false;
	rec_files.reserve(256);
	size_t oldSize = rec_files.size();
	intptr_t done = handle;
	while (done != -1)
	{
		string1024 fullPath;
		bool ignore = false;
		if (m_Flags.test(flNeedCheck))
		{
			xr_strcpy(fullPath, sizeof(fullPath), path);
			xr_strcat(fullPath, findData.name);
			// Anomaly Coop: a directory needs no ignore_path check (on Windows CreateFile without
			// FILE_FLAG_BACKUP_SEMANTICS always fails for a directory, so a checked rescan (Lua
			// file_list_open_ex) dropped every subfolder; access() on apple kept folders, the guard
			// keeps the two platforms on one rule)
			ignore = ignore_name(findData.name) || (!(findData.attrib & _A_SUBDIR) && ignore_path(fullPath));
		}
		else
		{
			ignore = ignore_name(findData.name);
		}
		if (!ignore)
			rec_files.push_back(findData);
		done = _findnext(handle, &findData);
	}
	_findclose(handle);
	size_t newSize = rec_files.size();
	if (newSize > oldSize)
	{
		std::sort(rec_files.begin() + oldSize, rec_files.end(), pred_str_ff);
		for (size_t i = oldSize; i < newSize; i++)
			ProcessOne(path, rec_files[i]);
		rec_files.erase(rec_files.begin() + oldSize, rec_files.end());
	}
	// insert self
	if (path && path[0] != 0)
		Register(path, 0xffffffff, 0, 0, 0, 0, 0);
	return true;
}

#ifdef XR_PLATFORM_APPLE
LPCSTR CLocatorAPI::mounted_path(const file& desc) const
{
	if (desc.vfs != VFS_MOUNTED || desc.ptr >= m_mounted.size())
		return nullptr;
	return *m_mounted[desc.ptr];
}

// Registers the files below `native_dir` as `virtual_dir` + their relative path ('\\' separators), depth first in name order.
void CLocatorAPI::mount_walk(const std::string& native_dir, const std::string& virtual_dir, mount_stats& st)
{
	DIR* dir = opendir(native_dir.c_str());
	if (!dir)
		return;
	struct Entry
	{
		std::string name;
		bool is_dir;
		u32 size;
		u32 mtime;
	};
	std::vector<Entry> entries;
	while (dirent* e = readdir(dir))
	{
		const char* n = e->d_name;
		// ".", "..", .DS_Store, AppleDouble "._x", .svn: hidden files, as in the scan of the game folder
		if (n[0] == '.' || 0 == strcmp(n, "Thumbs.db") || strchr(n, '\\'))
			continue;
		struct stat sb;
		if (fstatat(dirfd(dir), n, &sb, 0) != 0)
			continue; // dangling symlink, or gone
		if (S_ISDIR(sb.st_mode))
			entries.push_back({n, true, 0, 0});
		else if (S_ISREG(sb.st_mode))
		{
			if (sb.st_size > 0xffffffffll)
			{
				Msg("! mount: %s/%s is larger than 4 GB, ignored", native_dir.c_str(), n);
				continue;
			}
			entries.push_back({n, false, (u32)sb.st_size, (u32)sb.st_mtime});
		}
	}
	closedir(dir);
	std::sort(entries.begin(), entries.end(), [](const Entry& a, const Entry& b) { return a.name < b.name; });
	for (const Entry& e : entries)
	{
		const std::string native = native_dir + "/" + e.name;
		const std::string virt = virtual_dir + e.name;
		if (e.is_dir)
		{
			++st.folders;
			mount_walk(native, virt + "\\", st);
			continue;
		}
		m_mounted.push_back(shared_str(native.c_str()));
		Register(virt.c_str(), VFS_MOUNTED, 0, (u32)(m_mounted.size() - 1), e.size, e.size, e.mtime);
		++st.files;
	}
}

CLocatorAPI::mount_stats CLocatorAPI::mount_mod(LPCSTR mod_id, LPCSTR native_content_dir)
{
	mount_stats st = {};
	CTimer timer;
	timer.Start();

	// content/ is laid out like the game folder; its top-level names are matched ignoring case (archives made on Windows)
	std::string db_dir, gamedata_dir;
	if (DIR* dir = opendir(native_content_dir))
	{
		while (dirent* e = readdir(dir))
		{
			if (e->d_name[0] == '.')
				continue;
			std::string lower(e->d_name);
			for (char& c : lower)
				c = (char)tolower((unsigned char)c);
			struct stat sb;
			const std::string full = std::string(native_content_dir) + "/" + e->d_name;
			if (stat(full.c_str(), &sb) != 0 || !S_ISDIR(sb.st_mode))
				++st.skipped;
			else if (lower == "db")
				db_dir = full;
			else if (lower == "gamedata")
				gamedata_dir = full;
			else
				++st.skipped;
		}
		closedir(dir);
	}

	if (!db_dir.empty())
	{
		// archives, like the ones of db\addons (its subfolders too)
		string_path virt;
		xr_virtual_path(db_dir.c_str(), virt, sizeof(virt));
		xr_strcat(virt, sizeof(virt), "\\");
		xr_strlwr(virt);
		const size_t before = m_archives.size();
		bNoRecurse = FALSE;
		Recurse(virt);
		st.archives = (u32)(m_archives.size() - before);
	}
	if (!gamedata_dir.empty())
	{
		PathPairIt root = pathes.find("$fs_root$");
		R_ASSERT2(root != pathes.end(), "mount_mod: $fs_root$ is not defined yet");
		mount_walk(gamedata_dir, std::string(root->second->m_Path) + "gamedata\\", st);
	}
	st.ms = timer.GetElapsed_sec() * 1000.0;
	(void)mod_id;
	return st;
}
#endif // XR_PLATFORM_APPLE

bool file_handle_internal(LPCSTR file_name, u32& size, int& file_handle);
void* FileDownload(LPCSTR file_name, const int& file_handle, u32& file_size);

/*void CLocatorAPI::setup_fs_path(LPCSTR fs_name, string_path& fs_path)
{
    xr_strcpy(fs_path, fs_name ? fs_name : "");
    LPSTR slash = strrchr(fs_path, '\\');
    if (!slash)
        slash = strrchr(fs_path, '/');
    if (!slash)
    {
        xr_strcpy(fs_path, "");
        return;
    }

    *(slash + 1) = 0;
}*/

#ifdef XR_PLATFORM_APPLE
// Looks for fsgame.ltx in the working directory, its parent, the application directory and its parent. 'fs_name' may
// be an absolute path. On success fsltxPath holds the absolute virtual path of the file.
static void searchForFsltx(const char* fs_name, string_path& fsltxPath)
{
	const char* realFsltxName = fs_name ? fs_name : FSLTX;

	auto tryPath = [&](const std::string& candidate) -> bool
	{
		const char* native = xr_native_path(candidate.c_str());
		struct stat st;
		if (stat(native, &st) != 0 || !S_ISREG(st.st_mode))
			return false;
		char real[2048];
		if (!realpath(native, real))
			return false;
		xr_virtual_path(real, fsltxPath, sizeof(fsltxPath));
		return true;
	};

	const std::string name(realFsltxName);
	if (tryPath(name)) return; // absolute, or relative to the working directory
	if (tryPath("..\\" + name)) return;
	if (tryPath(std::string(Core.ApplicationPath) + name)) return;
	tryPath(std::string(Core.ApplicationPath) + "..\\" + name);
}
#else // XR_PLATFORM_APPLE
static void searchForFsltx(const char* fs_name, string_path& fsltxPath)
{
	//#TODO: Update code, when std::filesystem is out (not much work, standards don't change dramatically)
	const char* realFsltxName = nullptr;
	if (fs_name)
	{
		realFsltxName = fs_name;
	}
	else
	{
		realFsltxName = FSLTX;
	}

	//try in working dir
	if (std::experimental::filesystem::exists(realFsltxName))
	{
		xr_strcpy(fsltxPath, realFsltxName);
		return;
	}

	auto tryPathFunc = [realFsltxName](std::experimental::filesystem::path possibleLocationFsltx,
	                                   string_path& fsltxPath) -> bool
	{
		possibleLocationFsltx.append(realFsltxName);

		if (std::experimental::filesystem::exists(possibleLocationFsltx))
		{
			xr_strcpy(fsltxPath, possibleLocationFsltx.generic_string().c_str());
			return true;
		}
		return false;
	};

	//try parent directory
	if (tryPathFunc("../", fsltxPath)) return;

	//same for application path (fix for launching the game from discord)
	if (tryPathFunc(Core.ApplicationPath, fsltxPath)) return;

	//parent directory again
	std::experimental::filesystem::path test_path;
	test_path.assign(Core.ApplicationPath);
	test_path.append("../");

	if (tryPathFunc(test_path, fsltxPath)) return;
}
#endif // XR_PLATFORM_APPLE

IReader* CLocatorAPI::setup_fs_ltx(LPCSTR fs_name)
{
	string_path fs_path;
	memset(fs_path, 0, sizeof(fs_path));
	searchForFsltx(fs_name, fs_path);
	CHECK_OR_EXIT(fs_path[0] != 0,
	              make_string("Cannot find fsltx file: \"%s\"\nCheck your working directory", fs_name));
#ifdef XR_PLATFORM_APPLE
	// fs_path is an absolute virtual path here; its directory is the root of the game installation
	fsRoot = fs_path;
	fsRoot.erase(fsRoot.find_last_of('\\') + 1);
	xr_strlwr(fs_path);
#else
	xr_strlwr(fs_path);
	fsRoot = fs_path;
	fsRoot = std::experimental::filesystem::absolute(fsRoot);
	fsRoot = fsRoot.parent_path();
#endif

	Msg("using fs-ltx %s", fs_path);

	int file_handle;
	u32 file_size;
	IReader* result = nullptr;
	CHECK_OR_EXIT(file_handle_internal(fs_path, file_size, file_handle),
	              make_string("Cannot open file \"%s\".\nCheck your working folder.", fs_name));

	void* buffer = FileDownload(fs_path, file_handle, file_size);
	result = new CTempReader(buffer, (int)file_size, 0);

#ifdef DEBUG
	if (result && m_Flags.is(flBuildCopy | flReady))
		copy_file_to_build(result, fs_path);
#endif // DEBUG

	if (m_Flags.test(flDumpFileActivity))
		_register_open_file(result, fs_path);

	return (result);
}

void CLocatorAPI::_initialize(u32 flags, LPCSTR target_folder, LPCSTR fs_name)
{
	char _delimiter = '|'; //','
	if (m_Flags.is(flReady))return;
	CTimer t;
	t.Start();
	Log("Initializing File System...");
	size_t M1 = Memory.mem_usage();

	m_Flags.set(flags, TRUE);

	// scan root directory
	bNoRecurse = TRUE;
	string4096 buf;

	// append application path
	if (m_Flags.is(flScanAppRoot))
		append_path("$app_root$", Core.ApplicationPath, nullptr, FALSE);


	//-----------------------------------------------------------
	// append application data path
	// target folder
	if (m_Flags.is(flTargetFolderOnly))
	{
		append_path("$target_folder$", target_folder, nullptr, TRUE);
	}
	else
	{
		IReader* pFSltx = setup_fs_ltx(fs_name);
		// append all pathes    
		string_path id, root, add, def, capt;
		const char *lp_add, *lp_def, *lp_capt;
		string16 b_v;
		string4096 temp;

		while (!pFSltx->eof())
		{
			pFSltx->r_string(buf, sizeof(buf));
			if (buf[0] == ';') continue;

			_GetItem(buf, 0, id, '=');

			if (!m_Flags.is(flBuildCopy) && (0 == xr_strcmp(id, "$build_copy$")))
				continue;

			_GetItem(buf, 1, temp, '=');
			int cnt = _GetItemCount(temp, _delimiter);
			R_ASSERT2(cnt >= 3, temp);
			u32 fl = 0;
			_GetItem(temp, 0, b_v, _delimiter);

			if (CInifile::IsBOOL(b_v))
				fl |= FS_Path::flRecurse;

			_GetItem(temp, 1, b_v, _delimiter);
			if (CInifile::IsBOOL(b_v))
				fl |= FS_Path::flNotif;

			_GetItem(temp, 2, root, _delimiter);
			_GetItem(temp, 3, add, _delimiter);
			_GetItem(temp, 4, def, _delimiter);
			_GetItem(temp, 5, capt, _delimiter);
#ifdef XR_PLATFORM_APPLE
			// $mod_<id>$ = true | false | <native folder of the mod's content>: one mod, mounted here (mount_mod). The app shell writes
			// these from modlist.json, lowest priority first, between db\addons and the game folder's own gamedata
			if (0 == strncasecmp(id, "$mod_", 5))
			{
				string256 mod_id;
				xr_strcpy(mod_id, sizeof(mod_id), id + 5);
				if (size_t n = xr_strlen(mod_id); n && mod_id[n - 1] == '$')
					mod_id[n - 1] = 0;
				// Anomaly Coop: the mod's content folder sits outside $fs_root$: register the alias itself so a
				// manifest can name a file under it '$mod_<id>\db\...' instead of the absolute path
				// (FS.root_alias_of, used by relative_to_root in xrGame/coop).
				{
					string256 alias, alias_root;
					xr_strcpy(alias, sizeof(alias), id);
					xr_strlwr(alias);
					xr_strcpy(alias_root, sizeof(alias_root), root);
					xr_strlwr(alias_root);
					for (char* c = alias_root; *c; ++c)
						if (*c == '/') *c = '\\';
					if (!path_exist(alias))
						pathes.insert(mk_pair(xr_strdup(alias),
						                      xr_new<FS_Path>(xr_strdup(alias_root), nullptr, nullptr, nullptr, 0)));
				}
				const mount_stats st = mount_mod(mod_id, root);
				Msg("* mod %s: %u archives, %u files in %u folders mounted from gamedata (%.1f ms)%s", mod_id, st.archives, st.files,
				    st.folders, st.ms, st.skipped ? ", other entries ignored" : "");
				continue;
			}
#endif
			xr_strlwr(id);
#ifdef XR_PLATFORM_APPLE
			// fsgame.ltx may give roots as POSIX paths (the port's tools do); the registry only knows '\\'
			for (char* c = root; *c; ++c)
				if (*c == '/') *c = '\\';
			for (char* c = add; *c; ++c)
				if (*c == '/') *c = '\\';
#endif

			xr_strlwr(root);
			lp_add = (cnt >= 4) ? xr_strlwr(add) : nullptr;
			lp_def = (cnt >= 5) ? def : nullptr;
			lp_capt = (cnt >= 6) ? capt : nullptr;

			auto p_it = pathes.find(root);

			if (p_it == pathes.end() && xr_strcmp(root, "$fs_root$") == 0)
			{
				//Old good fsltx
				//replace root with predefined path
				//xr_strcpy(root, fsRoot.generic_string().c_str());
#ifdef XR_PLATFORM_APPLE
				FS_Path* P = new FS_Path(xr_strdup(fsRoot.c_str()), nullptr, nullptr, nullptr, 0);
#else
				FS_Path* P = new FS_Path(xr_strdup(fsRoot.generic_string().c_str()), nullptr, nullptr, nullptr, 0);
#endif
				pathes.insert(std::make_pair(xr_strdup("$fs_root$"), P));
				p_it = pathes.find(root);
			}

			FS_Path* P = new FS_Path((p_it != pathes.end()) ? p_it->second->m_Path : root, lp_add, lp_def, lp_capt, fl);
			bNoRecurse = !(fl & FS_Path::flRecurse);
			Recurse(P->m_Path);
			auto I = pathes.insert(std::make_pair(xr_strdup(id), P));
#ifndef DEBUG
			m_Flags.set(flCacheFiles, FALSE);
#endif // DEBUG

			//CHECK_OR_EXIT		(I.second,"The file 'fsgame.ltx' is corrupted (it contains duplicated lines).\nPlease reinstall the game or fix the problem manually.");
		}
		r_close(pFSltx);
		R_ASSERT(path_exist("$app_data_root$"));
	};


	Msg("File System Ready...");
	size_t M2 = Memory.mem_usage();
	Msg("FS: %d files cached %d archives, %lldKb memory used.", m_files.size(), m_archives.size(), (M2 - M1) / 1024);

	m_Flags.set(flReady, TRUE);

	Msg("Init FileSystem %f sec", t.GetElapsed_sec());
	//-----------------------------------------------------------
	if (strstr(Core.Params, "-overlaypath"))
	{
		string1024 c_newAppPathRoot;
		sscanf(strstr(Core.Params, "-overlaypath ") + 13, "%[^ ] ", c_newAppPathRoot);
#ifdef XR_PLATFORM_APPLE
		xr_virtual_path(c_newAppPathRoot, c_newAppPathRoot, sizeof(c_newAppPathRoot));
#endif
		FS_Path* pLogsPath = FS.get_path("$logs$");
		FS_Path* pAppdataPath = FS.get_path("$app_data_root$");


		if (pLogsPath) pLogsPath->_set_root(c_newAppPathRoot);
		if (pAppdataPath)
		{
			pAppdataPath->_set_root(c_newAppPathRoot);
			rescan_path(pAppdataPath->m_Path, pAppdataPath->m_Flags.is(FS_Path::flRecurse));
		}
	}

	rec_files.clear();
	//-----------------------------------------------------------

	CreateLog(0 != strstr(Core.Params, "-nolog"));
}

void CLocatorAPI::_destroy()
{
	FS_FILES_GUARD;
	CloseLog();

	for (files_it I = m_files.begin(); I != m_files.end(); I++)
	{
		char* str = LPSTR(I->name);
		xr_free(str);
	}
	m_files.clear();
	for (PathPairIt p_it = pathes.begin(); p_it != pathes.end(); p_it++)
	{
		char* str = LPSTR(p_it->first);
		xr_free(str);
		xr_delete(p_it->second);
	}
	pathes.clear();
	for (archives_it a_it = m_archives.begin(); a_it != m_archives.end(); a_it++)
	{
		xr_delete(a_it->header);
		a_it->close();
	}
	m_archives.clear();
}

const CLocatorAPI::file* CLocatorAPI::exist(const char* fn)
{
	FS_FILES_GUARD;
	files_it it = file_find_it(fn);
	return (it != m_files.end()) ? &(*it) : 0;
}

const CLocatorAPI::file* CLocatorAPI::exist(const char* path, const char* name)
{
	FS_FILES_GUARD;
	string_path temp;
	update_path(temp, path, name);
	return exist(temp);
}

const CLocatorAPI::file* CLocatorAPI::exist(string_path& fn, LPCSTR path, LPCSTR name)
{
	FS_FILES_GUARD;
	update_path(fn, path, name);
	return exist(fn);
}

const CLocatorAPI::file* CLocatorAPI::exist(string_path& fn, LPCSTR path, LPCSTR name, LPCSTR ext)
{
	FS_FILES_GUARD;
	string_path nm;
	strconcat(sizeof(nm), nm, name, ext);
	update_path(fn, path, nm);
	return exist(fn);
}

xr_vector<char*>* CLocatorAPI::file_list_open(const char* initial, const char* folder, u32 flags)
{
	FS_FILES_GUARD;
	string_path N;
	R_ASSERT(initial&&initial[0]);
	update_path(N, initial, folder);
	return file_list_open(N, flags);
}

xr_vector<char*>* CLocatorAPI::file_list_open(const char* _path, u32 flags)
{
	FS_FILES_GUARD;
	R_ASSERT(_path);
	VERIFY(flags);
	// проверить нужно ли пересканировать пути
	check_pathes();

	string_path N;

	if (path_exist(_path))
		update_path(N, _path, "");
	else
		xr_strcpy(N, sizeof(N), _path);

	file desc;
	desc.name = N;
	files_it I = m_files.find(desc);
	if (I == m_files.end()) return 0;

	xr_vector<char*>* dest = xr_new<xr_vector<char*>>();

	size_t base_len = xr_strlen(N);
	for (++I; I != m_files.end(); I++)
	{
		const file& entry = *I;
		if (0 != strncmp(entry.name, N, base_len)) break; // end of list
		const char* end_symbol = entry.name + xr_strlen(entry.name) - 1;
		if ((*end_symbol) != '\\')
		{
			// file
			if ((flags & FS_ListFiles) == 0) continue;

			const char* entry_begin = entry.name + base_len;
			if ((flags & FS_RootOnly) && strstr(entry_begin, "\\")) continue; // folder in folder
			dest->push_back(xr_strdup(entry_begin));
			LPSTR fname = dest->back();
			if (flags & FS_ClampExt) if (0 != strext(fname)) *strext(fname) = 0;
		}
		else
		{
			// folder
			if ((flags & FS_ListFolders) == 0)continue;
			const char* entry_begin = entry.name + base_len;

			if ((flags & FS_RootOnly) && (strstr(entry_begin, "\\") != end_symbol)) continue; // folder in folder

			dest->push_back(xr_strdup(entry_begin));
		}
	}
	return dest;
}

void CLocatorAPI::file_list_close(xr_vector<char*>*& lst)
{
	if (lst)
	{
		for (xr_vector<char*>::iterator I = lst->begin(); I != lst->end(); I++)
			xr_free(*I);
		xr_delete(lst);
	}
}

int CLocatorAPI::file_list(FS_FileSet& dest, LPCSTR path, u32 flags, LPCSTR mask)
{
	FS_FILES_GUARD;
	R_ASSERT(path);
	VERIFY(flags);
	// проверить нужно ли пересканировать пути
	check_pathes();

	string_path N;
	if (path_exist(path))
		update_path(N, path, "");
	else
		xr_strcpy(N, sizeof(N), path);

	file desc;
	desc.name = N;
	files_it I = m_files.find(desc);
	if (I == m_files.end()) return 0;

	SStringVec masks;
	_SequenceToList(masks, mask);
	BOOL b_mask = !masks.empty();

	size_t base_len = xr_strlen(N);
	for (++I; I != m_files.end(); ++I)
	{
		const file& entry = *I;
		if (0 != strncmp(entry.name, N, base_len)) break; // end of list
		LPCSTR end_symbol = entry.name + xr_strlen(entry.name) - 1;
		if ((*end_symbol) != '\\')
		{
			// file
			if ((flags & FS_ListFiles) == 0) continue;
			LPCSTR entry_begin = entry.name + base_len;
			if ((flags & FS_RootOnly) && strstr(entry_begin, "\\")) continue; // folder in folder
			// check extension
			if (b_mask)
			{
				bool bOK = false;
				for (SStringVecIt it = masks.begin(); it != masks.end(); it++)
				{
					if (PatternMatch(entry_begin, it->c_str()))
					{
						bOK = true;
						break;
					}
				}
				if (!bOK) continue;
			}
			FS_File file;
			if (flags & FS_ClampExt)
				file.name = EFS.ChangeFileExt(entry_begin, "");
			else
				file.name = entry_begin;
#ifdef XR_PLATFORM_APPLE
			u32 fl = (vfs_is_archive(entry.vfs) ? FS_File::flVFS : 0);
#else
			u32 fl = (entry.vfs != 0xffffffff ? FS_File::flVFS : 0);
#endif
			file.size = entry.size_real;
			file.time_write = entry.modif;
			file.attrib = fl;
			dest.insert(file);
		}
		else
		{
			// folder
			if ((flags & FS_ListFolders) == 0) continue;
			LPCSTR entry_begin = entry.name + base_len;

			if ((flags & FS_RootOnly) && (strstr(entry_begin, "\\") != end_symbol)) continue; // folder in folder
			u32 fl = FS_File::flSubDir | (entry.vfs ? FS_File::flVFS : 0);
			dest.insert(FS_File(entry_begin, entry.size_real, entry.modif, fl));
		}
	}
	return dest.size();
}

void CLocatorAPI::check_cached_files(LPSTR fname, const u32& fname_size, const file& desc, LPCSTR& source_name)
{
	// no lock of its own: r_open_impl holds FS_FILES_GUARD over the whole open (Anomaly Coop)
	string_path fname_copy;
	if (pathes.size() <= 1)
		return;

	if (!path_exist("$server_root$"))
		return;

	LPCSTR path_base = get_path("$server_root$")->m_Path;
	u32 len_base = xr_strlen(path_base);
	LPCSTR path_file = fname;
	u32 len_file = xr_strlen(path_file);
	if (len_file <= len_base)
		return;

	if ((len_base == 1) && (*path_base == '\\'))
		len_base = 0;

	if (0 != memcmp(path_base, fname, len_base))
		return;

	BOOL bCopy = FALSE;

	string_path fname_in_cache;
	update_path(fname_in_cache, "$cache$", path_file + len_base);
	files_it fit = file_find_it(fname_in_cache);
	if (fit != m_files.end())
	{
		// use
		const file& fc = *fit;
		if ((fc.size_real == desc.size_real) && (fc.modif == desc.modif))
		{
			// use
		}
		else
		{
			// copy & use
			Msg("copy: db[%X],cache[%X] - '%s', ", desc.modif, fc.modif, fname);
			bCopy = TRUE;
		}
	}
	else
	{
		// copy & use
		bCopy = TRUE;
	}

	// copy if need
	if (bCopy)
	{
		IReader* _src;
		if (desc.size_real < 256 * 1024) _src = xr_new<CFileReader>(fname);
		else _src = xr_new<CVirtualFileReader>(fname);
		IWriter* _dst = xr_new<CFileWriter>(fname_in_cache, false);
		_dst->w(_src->pointer(), _src->length());
		xr_delete(_dst);
		xr_delete(_src);
		set_file_age(fname_in_cache, desc.modif);
		Register(fname_in_cache, 0xffffffff, 0, 0, desc.size_real, desc.size_real, desc.modif);
	}

	// Use
	source_name = &fname_copy[0];
	xr_strcpy(fname_copy, sizeof(fname_copy), fname);
	xr_strcpy(fname, fname_size, fname_in_cache);
}

void CLocatorAPI::file_from_cache_impl(IReader*& R, LPSTR fname, const file& desc)
{
	if (desc.size_real < 16 * 1024)
	{
		R = xr_new<CFileReader>(fname);
		return;
	}

	R = xr_new<CVirtualFileReader>(fname);
}

void CLocatorAPI::file_from_cache_impl(CStreamReader*& R, LPSTR fname, const file& desc)
{
	CFileStreamReader* r = xr_new<CFileStreamReader>();
	r->construct(fname, BIG_FILE_READER_WINDOW_SIZE);
	R = r;
}

template <typename T>
void CLocatorAPI::file_from_cache(T*& R, LPSTR fname, const u32& fname_size, const file& desc, LPCSTR& source_name)
{
#ifdef DEBUG
    if (m_Flags.is(flCacheFiles))
        check_cached_files(fname, fname_size, desc, source_name);
#endif // DEBUG

	file_from_cache_impl(R, fname, desc);
}

#ifdef XR_PLATFORM_APPLE
// Reads [ptr, ptr+size) of an archive. Small ranges are pread() into a heap buffer, larger ones get a page-aligned
// read-only mmap window that is released when the reader is destroyed. Whole archives are never mapped: a window
// only ever spans one entry, so address space stays proportional to what is open (the iPad cannot map ~17 GB).
struct archive_range
{
	u8* data; // start of the entry bytes
	void* map_base; // non-null when mmap'ed
	size_t map_size;
};

static bool archive_read_range(CLocatorAPI::archive& A, u32 ptr, u32 size, u32 granularity, archive_range& out)
{
	out.map_base = NULL;
	out.map_size = 0;
	if (size >= PACK_MMAP_THRESHOLD)
	{
		const u32 start = (ptr / granularity) * granularity;
		const size_t map_size = (size_t)(ptr - start) + size;
		void* base = mmap(NULL, map_size, PROT_READ, MAP_PRIVATE, A.fd(), (off_t)start);
		if (base != MAP_FAILED)
		{
			out.map_base = base;
			out.map_size = map_size;
			xr_apple_map_note(XR_MAP_ARCHIVE, (long long)map_size); // counter for docs/web-port/MEMORY.md
			out.data = (u8*)base + (ptr - start);
			return true;
		}
		// address space or mapping limits: fall through to a plain read
	}
	u8* buffer = xr_alloc<u8>(size ? size : 1);
	size_t done = 0;
	while (done < size)
	{
		ssize_t got = pread(A.fd(), buffer + done, size - done, (off_t)ptr + (off_t)done);
		if (got < 0 && errno == EINTR) continue;
		if (got <= 0)
		{
			xr_free(buffer);
			return false;
		}
		done += (size_t)got;
	}
	out.data = buffer;
	return true;
}

void CLocatorAPI::file_from_archive(IReader*& R, LPCSTR fname, const file& desc)
{
	// Archived one
	archive& A = m_archives[desc.vfs];
	archive_range range;
	R_ASSERT3(archive_read_range(A, desc.ptr, desc.size_compressed, dwAllocGranularity, range),
	          "cannot read from archive", fname);

	if (desc.size_real == desc.size_compressed)
	{
		if (range.map_base)
			R = xr_new<CPackReader>(range.map_base, range.map_size, range.data, desc.size_real);
		else
			R = xr_new<CTempReader>(range.data, desc.size_real, 0); // owns the pread() buffer
		return;
	}

	// Compressed
	u8* dest = xr_alloc<u8>(desc.size_real);
	rtc_decompress(dest, desc.size_real, range.data, desc.size_compressed);
	R = xr_new<CTempReader>(dest, desc.size_real, 0);
	if (range.map_base)
	{
		xr_apple_map_note(XR_MAP_ARCHIVE, -(long long)range.map_size);
		munmap(range.map_base, range.map_size);
	}
	else
		xr_free(range.data);
}

void CLocatorAPI::file_from_archive(CStreamReader*& R, LPCSTR fname, const file& desc)
{
	archive& A = m_archives[desc.vfs];
	R_ASSERT2(
		desc.size_compressed == desc.size_real,
		make_string(
			"cannot use stream reading for compressed data %s, do not compress data to be streamed",
			fname
		)
	);

	R = xr_new<CStreamReader>();
	R->construct(
		(HANDLE)(intptr_t)(A.fd() + 1),
		desc.ptr,
		desc.size_compressed,
		A.size,
		BIG_FILE_READER_WINDOW_SIZE
	);
}
#else // XR_PLATFORM_APPLE
void CLocatorAPI::file_from_archive(IReader*& R, LPCSTR fname, const file& desc)
{
	// Archived one
	archive& A = m_archives[desc.vfs];
	u32 start = (desc.ptr / dwAllocGranularity) * dwAllocGranularity;
	u32 end = (desc.ptr + desc.size_compressed) / dwAllocGranularity;
	if ((desc.ptr + desc.size_compressed) % dwAllocGranularity) end += 1;
	end *= dwAllocGranularity;
	if (end > A.size) end = A.size;
	u32 sz = (end - start);
	u8* ptr = (u8*)MapViewOfFile(A.hSrcMap, FILE_MAP_READ, 0, start, sz);
	VERIFY3(ptr, "cannot create file mapping on file", fname);

	string512 temp;
	xr_sprintf(temp, sizeof(temp), "%s:%s", *A.path, fname);

#ifdef FS_DEBUG
    register_file_mapping(ptr, sz, temp);
#endif // DEBUG

	u32 ptr_offs = desc.ptr - start;
	if (desc.size_real == desc.size_compressed)
	{
		R = xr_new<CPackReader>(ptr, ptr + ptr_offs, desc.size_real);
		return;
	}

	// Compressed
	u8* dest = xr_alloc<u8>(desc.size_real);
	rtc_decompress(dest, desc.size_real, ptr + ptr_offs, desc.size_compressed);
	R = xr_new<CTempReader>(dest, desc.size_real, 0);
	UnmapViewOfFile(ptr);

#ifdef FS_DEBUG
    unregister_file_mapping(ptr, sz);
#endif // DEBUG
}

void CLocatorAPI::file_from_archive(CStreamReader*& R, LPCSTR fname, const file& desc)
{
	archive& A = m_archives[desc.vfs];
	R_ASSERT2(
		desc.size_compressed == desc.size_real,
		make_string(
			"cannot use stream reading for compressed data %s, do not compress data to be streamed",
			fname
		)
	);

	R = xr_new<CStreamReader>();
	R->construct(
		A.hSrcMap,
		desc.ptr,
		desc.size_compressed,
		A.size,
		BIG_FILE_READER_WINDOW_SIZE
	);
}
#endif // XR_PLATFORM_APPLE

void CLocatorAPI::copy_file_to_build(IWriter* W, IReader* r)
{
	W->w(r->pointer(), r->length());
}

void CLocatorAPI::copy_file_to_build(IWriter* W, CStreamReader* r)
{
	u32 buffer_size = r->length();
	u8* buffer = xr_alloc<u8>(buffer_size);
	r->r(buffer, buffer_size);
	W->w(buffer, buffer_size);
	xr_free(buffer);
	r->seek(0);
}

template <typename T>
void CLocatorAPI::copy_file_to_build(T*& r, LPCSTR source_name)
{
	string_path cpy_name;
	string_path e_cpy_name;
	FS_Path* P;
	//if (!(source_name==strstr(source_name,(P=get_path("$server_root$"))->m_Path)||
	// source_name==strstr(source_name,(P=get_path("$server_data_root$"))->m_Path)))
	// return;

	string_path fs_root;
	update_path(fs_root, "$fs_root$", "");
	LPCSTR const position = strstr(source_name, fs_root);
	if (position == source_name)
		update_path(cpy_name, "$build_copy$", source_name + xr_strlen(fs_root));
	else
		update_path(cpy_name, "$build_copy$", source_name);

	IWriter* W = w_open(cpy_name);
	if (!W)
	{
		Log("!Can't build:", source_name);
		return;
	}

	copy_file_to_build(W, r);
	w_close(W);
	set_file_age(cpy_name, get_file_age(source_name));
	if (!m_Flags.is(flEBuildCopy))
		return;

	LPCSTR ext = strext(cpy_name);
	if (!ext)
		return;

	IReader* R = 0;
	if (0 == xr_strcmp(ext, ".dds"))
	{
		P = get_path("$game_textures$");
		update_path(e_cpy_name, "$textures$", source_name + xr_strlen(P->m_Path));
		// tga
		*strext(e_cpy_name) = 0;
		xr_strcat(e_cpy_name, ".tga");
		r_close(R = r_open(e_cpy_name));
		// thm
		*strext(e_cpy_name) = 0;
		xr_strcat(e_cpy_name, ".thm");
		r_close(R = r_open(e_cpy_name));
		return;
	}

	if (0 == xr_strcmp(ext, ".ogg"))
	{
		P = get_path("$game_sounds$");
		update_path(e_cpy_name, "$sounds$", source_name + xr_strlen(P->m_Path));
		// wav
		*strext(e_cpy_name) = 0;
		xr_strcat(e_cpy_name, ".wav");
		r_close(R = r_open(e_cpy_name));
		// thm
		*strext(e_cpy_name) = 0;
		xr_strcat(e_cpy_name, ".thm");
		r_close(R = r_open(e_cpy_name));
		return;
	}

	if (0 == xr_strcmp(ext, ".object"))
	{
		xr_strcpy(e_cpy_name, sizeof(e_cpy_name), source_name);
		// object thm
		*strext(e_cpy_name) = 0;
		xr_strcat(e_cpy_name, ".thm");
		R = r_open(e_cpy_name);
		if (R) r_close(R);
	}
}

bool CLocatorAPI::check_for_file(LPCSTR path, LPCSTR _fname, string_path& fname, const file*& desc)
{
	FS_FILES_GUARD;
	// проверить нужно ли пересканировать пути
	check_pathes();

	// correct path
	xr_strcpy(fname, _fname);
	xr_strlwr(fname);
	if (path && path[0])
		update_path(fname, path, fname);

	// Search entry
	file desc_f;
	desc_f.name = fname;

	files_it I = m_files.find(desc_f);
	if (I == m_files.end())
		return (false);

#ifdef XR_PLATFORM_APPLE
	__atomic_fetch_add(&dwOpenCounter, 1u, __ATOMIC_RELAXED); // files are opened from several threads; the count drives the disk icon
#else
	++dwOpenCounter;
#endif
	desc = &*I;
	return (true);
}

#include "../xrGame/Actor_Flags.h"

template <typename T>
T* CLocatorAPI::r_open_impl(LPCSTR path, LPCSTR _fname)
{
	FS_FILES_GUARD; // Anomaly Coop
	PROF_EVENT("r_open_impl");
	T* R = 0;
	string_path fname;
	const file* desc = 0;
	LPCSTR source_name = &fname[0];

	if (!check_for_file(path, _fname, fname, desc))
	{
		if (m_Flags.test(flPrintLTX))
			Log("Warning : Unable to find", _fname);
		return (0);
	}

	// OK, analyse
	if (0xffffffff == desc->vfs)
		file_from_cache(R, fname, sizeof(fname), *desc, source_name);
#ifdef XR_PLATFORM_APPLE
	else if (VFS_MOUNTED == desc->vfs)
	{
		// a mod's file: registered in the game's folders, read from where it lies
		LPCSTR real = mounted_path(*desc);
		R_ASSERT3(real, "mounted file without a path", fname);
		string_path real_name;
		xr_strcpy(real_name, sizeof(real_name), real);
		file_from_cache(R, real_name, sizeof(real_name), *desc, source_name);
	}
#endif
	else
		file_from_archive(R, fname, *desc);

#ifdef DEBUG
    if (R && m_Flags.is(flBuildCopy | flReady))
        copy_file_to_build(R, source_name);
#endif // DEBUG

	if (m_Flags.test(flDumpFileActivity))
		_register_open_file(R, fname);

	return (R);
}

CStreamReader* CLocatorAPI::rs_open(LPCSTR path, LPCSTR _fname)
{
	return (r_open_impl<CStreamReader>(path, _fname));
}

IReader* CLocatorAPI::r_open(LPCSTR path, LPCSTR _fname)
{
	return (r_open_impl<IReader>(path, _fname));
}

void CLocatorAPI::r_close(IReader*& fs)
{
	if (m_Flags.test(flDumpFileActivity))
		_unregister_open_file(fs);

	xr_delete(fs);
}

void CLocatorAPI::r_close(CStreamReader*& fs)
{
	if (m_Flags.test(flDumpFileActivity))
		_unregister_open_file(fs);

	fs->close();
}

IWriter* CLocatorAPI::w_open(LPCSTR path, LPCSTR _fname)
{
	string_path fname;
	xr_strcpy(fname, _fname);
	xr_strlwr(fname); //,".$");
	if (path && path[0]) update_path(fname, path, fname);
	CFileWriter* W = xr_new<CFileWriter>(fname, false);
#ifdef _EDITOR
    if (!W->valid()) xr_delete(W);
#endif
	return W;
}

IWriter* CLocatorAPI::w_open_ex(LPCSTR path, LPCSTR _fname)
{
	string_path fname;
	xr_strcpy(fname, _fname);
	xr_strlwr(fname); //,".$");
	if (path && path[0]) update_path(fname, path, fname);
	CFileWriter* W = xr_new<CFileWriter>(fname, true);
#ifdef _EDITOR
    if (!W->valid()) xr_delete(W);
#endif
	return W;
}

void CLocatorAPI::w_close(IWriter*& S)
{
	FS_FILES_GUARD; // Anomaly Coop
	if (S)
	{
		R_ASSERT(S->fName.size());
		string_path fname;
		xr_strcpy(fname, sizeof(fname), S->fName.c_str());
		bool bReg = S->valid();
		xr_delete(S);

		if (bReg)
		{
			struct stat st;
			xr_stat(fname, &st);
			Register(fname, 0xffffffff, 0, 0, st.st_size, st.st_size, (u32)st.st_mtime);
		}
	}
}

CLocatorAPI::files_it CLocatorAPI::file_find_it(LPCSTR fname)
{
	FS_FILES_GUARD;
	// проверить нужно ли пересканировать пути
	check_pathes();

	file desc_f;
	string_path file_name;
	VERIFY(xr_strlen(fname)*sizeof(char) < sizeof(file_name));
	xr_strcpy(file_name, sizeof(file_name), fname);
	desc_f.name = file_name;
	// desc_f.name = xr_strlwr(xr_strdup(fname));
	files_it I = m_files.find(desc_f);
	// xr_free (desc_f.name);
	return (I);
}

BOOL CLocatorAPI::dir_delete(LPCSTR path, LPCSTR nm, BOOL remove_files)
{
	FS_FILES_GUARD;
	string_path fpath;
	if (path && path[0]) update_path(fpath, path, nm);
	else xr_strcpy(fpath, sizeof(fpath), nm);

	files_set folders;
	files_it I;
	// remove files
	I = file_find_it(fpath);
	if (I != m_files.end())
	{
		size_t base_len = xr_strlen(fpath);
		for (; I != m_files.end();)
		{
			files_it cur_item = I;
			const file& entry = *cur_item;
			I = cur_item;
			I++;
			if (0 != strncmp(entry.name, fpath, base_len)) break; // end of list
			const char* end_symbol = entry.name + xr_strlen(entry.name) - 1;
			if ((*end_symbol) != '\\')
			{
				// const char* entry_begin = entry.name+base_len;
				if (!remove_files) return FALSE;
				xr_unlink(entry.name);
				m_files.erase(cur_item);
			}
			else
			{
				folders.insert(entry);
			}
		}
	}
	// remove folders
	files_set::reverse_iterator r_it = folders.rbegin();
	for (; r_it != folders.rend(); r_it++)
	{
		const char* end_symbol = r_it->name + xr_strlen(r_it->name) - 1;
		if ((*end_symbol) == '\\')
		{
			_rmdir(r_it->name);
			m_files.erase(*r_it);
		}
	}
	return TRUE;
}

void CLocatorAPI::file_delete(LPCSTR path, LPCSTR nm)
{
	FS_FILES_GUARD;
	string_path fname;
	if (path && path[0]) update_path(fname, path, nm);
	else xr_strcpy(fname, sizeof(fname), nm);

	const files_it I = file_find_it(fname);
	if (I != m_files.end())
	{
		// remove file
		xr_unlink(I->name);
		char* str = LPSTR(I->name);
		xr_free(str);
		m_files.erase(I);
	}
}

void CLocatorAPI::file_copy(LPCSTR src, LPCSTR dest)
{
	FS_FILES_GUARD; // Anomaly Coop
	if (exist(src))
	{
		IReader* S = r_open(src);
		if (S)
		{
			IWriter* D = w_open(dest);
			if (D)
			{
				D->w(S->pointer(), S->length());
				w_close(D);
			}
			r_close(S);
		}
	}
}

void CLocatorAPI::file_rename(LPCSTR src, LPCSTR dest, bool bOwerwrite)
{
	FS_FILES_GUARD;
	files_it S = file_find_it(src);
	if (S != m_files.end())
	{
		files_it D = file_find_it(dest);
		if (D != m_files.end())
		{
			if (!bOwerwrite) return;
			xr_unlink(D->name);
			char* str = LPSTR(D->name);
			xr_free(str);
			m_files.erase(D);
		}

		file new_desc = *S;
		// remove existing item
		char* str = LPSTR(S->name);
		xr_free(str);
		m_files.erase(S);
		// insert updated item
		new_desc.name = xr_strlwr(xr_strdup(dest));
		m_files.insert(new_desc);

		// physically rename file
		VerifyPath(dest);
		xr_rename(src, dest);
	}
}

int CLocatorAPI::file_length(LPCSTR src)
{
	FS_FILES_GUARD;
	files_it I = file_find_it(src);
	return (I != m_files.end()) ? I->size_real : -1;
}

bool CLocatorAPI::path_exist(LPCSTR path)
{
	PathPairIt P = pathes.find(path);
	return (P != pathes.end());
}

FS_Path* CLocatorAPI::append_path(LPCSTR path_alias, LPCSTR root, LPCSTR add, BOOL recursive)
{
	VERIFY(root/**&&root[0]/**/);
	VERIFY(false == path_exist(path_alias));
	FS_Path* P = xr_new<FS_Path>(root, add, LPCSTR(0), LPCSTR(0), 0);
	bNoRecurse = !recursive;
	Recurse(P->m_Path);
	pathes.insert(mk_pair(xr_strdup(path_alias), P));
	return P;
}

FS_Path* CLocatorAPI::get_path(LPCSTR path)
{
	PathPairIt P = pathes.find(path);
	R_ASSERT2(P != pathes.end(), path);
	return P->second;
}

bool CLocatorAPI::root_alias_of(LPCSTR virtual_path, string_path& alias_out, size_t& root_len) const
{
	// Anomaly Coop: see LocatorAPI.h. Only reads the alias registry.
	alias_out[0] = 0;
	root_len = 0;
	if (!virtual_path || !virtual_path[0])
		return false;
	string_path lowered;
	xr_strcpy(lowered, sizeof(lowered), virtual_path);
	xr_strlwr(lowered);
	for (char& c : lowered)
		if (c == '/') c = '\\';
	const size_t len = xr_strlen(lowered);
	size_t best = 0;
	// the method is const: iterate the registry with const iterators
	PathConstPairIt best_it = pathes.end();
	for (PathConstPairIt P = pathes.begin(); P != pathes.end(); ++P)
	{
		if (!P->second || !P->second->m_Path || !P->second->m_Path[0])
			continue;
		string_path root;
		xr_strcpy(root, sizeof(root), P->second->m_Path);
		xr_strlwr(root);
		for (char& c : root)
			if (c == '/') c = '\\';
		const size_t rl = xr_strlen(root);
		if (rl == 0 || rl > len || strncmp(lowered, root, rl) != 0)
			continue;
		// a prefix counts only on a separator boundary (or when the path is the root itself)
		if (rl < len && lowered[rl - 1] != '\\' && lowered[rl] != '\\')
			continue;
		if (rl >= best)
		{
			best = rl;
			best_it = P;
		}
	}
	if (best_it == pathes.end())
		return false;
	xr_strcpy(alias_out, sizeof(alias_out), best_it->first);
	root_len = best;
	return true;
}

LPCSTR CLocatorAPI::update_path(string_path& dest, LPCSTR initial, LPCSTR src)
{
	return get_path(initial)->_update(dest, src);
}

/*
void CLocatorAPI::update_path(xr_string& dest, LPCSTR initial, LPCSTR src)
{
return get_path(initial)->_update(dest,src);
}*/

u32 CLocatorAPI::get_file_age(LPCSTR nm)
{
	FS_FILES_GUARD;
	// проверить нужно ли пересканировать пути
	check_pathes();

	files_it I = file_find_it(nm);
	return (I != m_files.end()) ? I->modif : u32(-1);
}

void CLocatorAPI::set_file_age(LPCSTR nm, u32 age)
{
	FS_FILES_GUARD;
	// проверить нужно ли пересканировать пути
	check_pathes();

	// set file
	_utimbuf tm;
	tm.actime = age;
	tm.modtime = age;
	int res = _utime(nm, &tm);
	if (0 != res)
	{
		Msg("!Can't set file age: '%s'. Error: '%s'", nm, _sys_errlist[errno]);
	}
	else
	{
		// update record
		files_it I = file_find_it(nm);
		if (I != m_files.end())
		{
			file& F = (file&)*I;
			F.modif = age;
		}
	}
}

void CLocatorAPI::rescan_path(LPCSTR full_path, BOOL bRecurse)
{
	FS_FILES_GUARD;
	file desc;
	desc.name = full_path;
	files_it I = m_files.lower_bound(desc);
	if (I == m_files.end()) return;

	size_t base_len = xr_strlen(full_path);
	for (; I != m_files.end();)
	{
		files_it cur_item = I;
		const file& entry = *cur_item;
		I = cur_item;
		I++;
		if (0 != strncmp(entry.name, full_path, base_len)) break; // end of list
		if (entry.vfs != 0xFFFFFFFF) continue;
		const char* entry_begin = entry.name + base_len;
		if (!bRecurse && strstr(entry_begin, "\\")) continue;
		// erase item
		char* str = LPSTR(cur_item->name);
		xr_free(str);
		m_files.erase(cur_item);
	}
	bNoRecurse = !bRecurse;
	Recurse(full_path);
}

void CLocatorAPI::rescan_pathes()
{
	FS_FILES_GUARD;
	m_Flags.set(flNeedRescan, FALSE);
	for (PathPairIt p_it = pathes.begin(); p_it != pathes.end(); p_it++)
	{
		FS_Path* P = p_it->second;
		if (P->m_Flags.is(FS_Path::flNeedRescan))
		{
			rescan_path(P->m_Path, P->m_Flags.is(FS_Path::flRecurse));
			P->m_Flags.set(FS_Path::flNeedRescan, FALSE);
		}
	}
}

void CLocatorAPI::lock_rescan()
{
	m_iLockRescan++;
}

void CLocatorAPI::unlock_rescan()
{
	m_iLockRescan--;
	VERIFY(m_iLockRescan >= 0);
	if ((0 == m_iLockRescan) && m_Flags.is(flNeedRescan))
		rescan_pathes();
}

void CLocatorAPI::check_pathes()
{
	FS_FILES_GUARD;
	if (m_Flags.is(flNeedRescan) && (0 == m_iLockRescan))
	{
		lock_rescan();
		rescan_pathes();
		unlock_rescan();
	}
}

BOOL CLocatorAPI::can_write_to_folder(LPCSTR path)
{
	if (path && path[0])
	{
		string_path temp;
		LPCSTR fn = "$!#%TEMP%#!$.$$$";
		strconcat(sizeof(temp), temp, path, path[xr_strlen(path) - 1] != '\\' ? "\\" : "", fn);
		FILE* hf = xr_fopen(temp, "wb");
		if (hf == 0) return FALSE;
		else
		{
			fclose(hf);
			xr_unlink(temp);
			return TRUE;
		}
	}
	else
	{
		return FALSE;
	}
}

BOOL CLocatorAPI::can_write_to_alias(LPCSTR path)
{
	string_path temp;
	update_path(temp, path, "");
	return can_write_to_folder(temp);
}

BOOL CLocatorAPI::can_modify_file(LPCSTR fname)
{
	FILE* hf = xr_fopen(fname, "r+b");
	if (hf)
	{
		fclose(hf);
		return TRUE;
	}
	else
	{
		return FALSE;
	}
}

BOOL CLocatorAPI::can_modify_file(LPCSTR path, LPCSTR name)
{
	string_path temp;
	update_path(temp, path, name);
	return can_modify_file(temp);
}
