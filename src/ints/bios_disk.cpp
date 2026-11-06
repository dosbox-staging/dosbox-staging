// SPDX-FileCopyrightText:  2002-2021 The DOSBox Team
// SPDX-License-Identifier: GPL-2.0-or-later

#include "ints/bios_disk.h"

#include <algorithm>
#include <cassert>
#include <utility>
#include <vector>

#include "cpu/callback.h"
#include "cpu/registers.h"
#include "dos/dos.h" /* for Drives[] */
#include "dos/drives.h"
#include "gui/mapper.h"
#include "hardware/memory.h"
#include "ints/raw_disk_image.h"
#include "utils/checks.h"
#include "utils/string_utils.h"

static const std::vector<DiskGeometry> disk_geometry_list = {
        { 160,  8, 1, 40, 0}, // SS/DD 5.25"
        { 180,  9, 1, 40, 0}, // SS/DD 5.25"
        { 200, 10, 1, 40, 0}, // SS/DD 5.25" (booters)
        { 320,  8, 2, 40, 1}, // DS/DD 5.25"
        { 360,  9, 2, 40, 1}, // DS/DD 5.25"
        { 400, 10, 2, 40, 1}, // DS/DD 5.25" (booters)
        { 720,  9, 2, 80, 3}, // DS/DD 3.5"
        {1200, 15, 2, 80, 2}, // DS/HD 5.25"
        {1440, 18, 2, 80, 4}, // DS/HD 3.5"
        {1520, 19, 2, 80, 2}, // DS/HD 5.25" (XDF)
        {1680, 21, 2, 80, 4}, // DS/HD 3.5"  (DMF)
        {1720, 21, 2, 82, 4}, // DS/HD 3.5"  (DMF)
        {1840, 23, 2, 80, 4}, // DS/HD 3.5"  (XDF)
        {2880, 36, 2, 80, 6}, // DS/ED 3.5"
};

const std::vector<DiskGeometry>& BIOS_GetDiskGeometryList()
{
	return disk_geometry_list;
}

callback_number_t call_int13 = 0;
Bitu diskparm0, diskparm1;
static uint8_t last_status;
static uint8_t last_drive;
uint16_t imgDTASeg;
RealPt imgDTAPtr;
DOS_DTA* imgDTA;
bool killRead;
static bool swapping_requested;

void BIOS_SetEquipment(uint16_t equipment);

/* 2 floppys and 2 harddrives, max */
std::array<std::shared_ptr<EmulatedDisk>, MAX_DISK_IMAGES> imageDiskList = {};
std::array<std::shared_ptr<EmulatedDisk>, MAX_SWAPPABLE_DISKS> diskSwap  = {};

unsigned int swapPosition;

void updateDPT(void)
{
	uint32_t tmpheads, tmpcyl, tmpsect, tmpsize;
	if (imageDiskList[2]) {
		PhysPt dp0physaddr = CALLBACK_PhysPointer(diskparm0);
		imageDiskList[2]->Get_Geometry(&tmpheads, &tmpcyl, &tmpsect, &tmpsize);
		phys_writew(dp0physaddr, (uint16_t)tmpcyl);
		phys_writeb(dp0physaddr + 0x2, (uint8_t)tmpheads);
		phys_writew(dp0physaddr + 0x3, 0);
		phys_writew(dp0physaddr + 0x5, (uint16_t)-1);
		phys_writeb(dp0physaddr + 0x7, 0);
		phys_writeb(dp0physaddr + 0x8,
		            (0xc0 | (((imageDiskList[2]->heads) > 8) << 3)));
		phys_writeb(dp0physaddr + 0x9, 0);
		phys_writeb(dp0physaddr + 0xa, 0);
		phys_writeb(dp0physaddr + 0xb, 0);
		phys_writew(dp0physaddr + 0xc, (uint16_t)tmpcyl);
		phys_writeb(dp0physaddr + 0xe, (uint8_t)tmpsect);
	}
	if (imageDiskList[3]) {
		PhysPt dp1physaddr = CALLBACK_PhysPointer(diskparm1);
		imageDiskList[3]->Get_Geometry(&tmpheads, &tmpcyl, &tmpsect, &tmpsize);
		phys_writew(dp1physaddr, (uint16_t)tmpcyl);
		phys_writeb(dp1physaddr + 0x2, (uint8_t)tmpheads);
		phys_writeb(dp1physaddr + 0xe, (uint8_t)tmpsect);
	}
}

void incrementFDD(void)
{
	uint16_t equipment = mem_readw(BIOS_CONFIGURATION);
	if (equipment & 1) {
		Bitu numofdisks = (equipment >> 6) & 3;
		numofdisks++;
		if (numofdisks > 1) {
			numofdisks = 1; // max 2 floppies at the moment
		}
		equipment &= ~0x00C0;
		equipment |= (numofdisks << 6);
	} else {
		equipment |= 1;
	}
	BIOS_SetEquipment(equipment);
}

template <typename T, size_t N>
static size_t disk_array_prefix_size(const std::array<T, N>& images)
{
	size_t num = 0;
	for (const auto& disk : images) {
		if (!disk) {
			break;
		}
		num++;
	}
	return num;
}

void swapInDisks(unsigned int swap_position)
{
	const size_t boot_disks_num = disk_array_prefix_size(diskSwap);
	if (boot_disks_num == 0) {
		return;
	}

	assert(swap_position < boot_disks_num);
	const unsigned int pos_1 = swap_position;
	const unsigned int pos_2 = (swap_position + 1) % boot_disks_num;

	imageDiskList[0] = diskSwap[pos_1];
	LOG_MSG("Loaded disk A from swaplist position %u - \"%s\"",
	        pos_1,
	        diskSwap[pos_1]->diskname);

	imageDiskList[1] = diskSwap[pos_2];
	LOG_MSG("Loaded disk B from swaplist position %u - \"%s\"",
	        pos_2,
	        diskSwap[pos_2]->diskname);
}

bool getSwapRequest(void)
{
	bool sreq          = swapping_requested;
	swapping_requested = false;
	return sreq;
}

void swapInNextDisk(bool pressed)
{
	if (!pressed) {
		return;
	}
	DriveManager::CycleAllDisks();
	/* Hack/feature: rescan all disks as well */
	LOG_MSG("Diskcaching reset for normal mounted drives.");
	for (Bitu i = 0; i < DOS_DRIVES; i++) {
		if (Drives[i]) {
			Drives[i]->EmptyCache();
		}
	}
	swapPosition++;
	if (!diskSwap[swapPosition]) {
		swapPosition = 0;
	}
	swapInDisks(swapPosition);
	swapping_requested = true;
}

uint8_t EmulatedDisk::Read_Sector(uint32_t head, uint32_t cylinder,
                               uint32_t sector, void* data)
{
	uint32_t sectnum;

	sectnum = ((cylinder * heads + head) * sectors) + sector - 1L;

	return Read_AbsoluteSector(sectnum, data);
}

namespace {

constexpr uint8_t DiskSuccess              = 0x00;
constexpr uint8_t DiskWriteFailure         = 0x05;
constexpr uint8_t DiskIoFailure            = 0xff;
constexpr auto DefaultSectorSizeBytes      = 512;
constexpr auto FloppyExtraSizeToleranceKib = 1;

} // namespace

#if defined(__GNUC__)
#pragma GCC diagnostic push
#endif
CHECK_NARROWING();

void EmulatedDisk::PerformIoDelay() const
{
	// DOS performs its own delay in the INT 21h handler.
	if (DOS_IsGuestOsBooted()) {
		const auto type = hardDrive ? DiskType::HardDisk : DiskType::Floppy;
		DOS_PerformDiskIoDelay(static_cast<uint16_t>(sector_size), type);
	}
}

uint8_t EmulatedDisk::Read_AbsoluteSector(const uint32_t sectnum, void* data)
{
	const auto result = image->ReadSector(sectnum,
	                                      {static_cast<uint8_t*>(data), sector_size},
	                                      [this] { PerformIoDelay(); });
	return result.error == DiskImageError::None ? DiskSuccess : DiskIoFailure;
}

uint8_t EmulatedDisk::Write_Sector(uint32_t head, uint32_t cylinder,
                                uint32_t sector, void* data)
{
	uint32_t sectnum;

	sectnum = ((cylinder * heads + head) * sectors) + sector - 1L;

	return Write_AbsoluteSector(sectnum, data);
}

uint8_t EmulatedDisk::Write_AbsoluteSector(const uint32_t sectnum, void* data)
{
	const auto result = image->WriteSector(sectnum,
	                                       {static_cast<const uint8_t*>(data),
	                                        sector_size},
	                                       [this] { PerformIoDelay(); });
	if (result.error == DiskImageError::SeekFailed ||
	    result.error == DiskImageError::InvalidRequest) {
		return DiskIoFailure;
	}
	if (result.error != DiskImageError::None || result.bytes_transferred == 0) {
		return DiskWriteFailure;
	}
	return DiskSuccess;
}

bool EmulatedDisk::IsReadOnly() const
{
	return image->IsReadOnly();
}

EmulatedDisk::EmulatedDisk(FILE* img_file, const char* img_name,
                           const uint32_t img_size_k, const bool is_hdd,
                           const bool read_only)
        : EmulatedDisk(std::make_unique<RawDiskImage>(img_file, img_name, read_only),
                       img_name, img_size_k, is_hdd)
{}

EmulatedDisk::EmulatedDisk(std::unique_ptr<DiskImage> image, const char* img_name,
                           const uint32_t img_size_k, const bool is_hdd)
        : hardDrive(is_hdd),
          active(false),
          floppytype(0),
          sector_size(DefaultSectorSizeBytes),
          heads(0),
          cylinders(0),
          sectors(0),
          image(std::move(image))
{
	assert(this->image);
	std::fill(std::begin(diskname), std::end(diskname), '\0');
	safe_strcpy(diskname, img_name);
	if (!is_hdd) {
		bool founddisk = false;
		for (uint8_t i = 0; i < disk_geometry_list.size(); ++i) {
			const auto& geo = disk_geometry_list[i];
			if (geo.ksize == img_size_k ||
			    geo.ksize + FloppyExtraSizeToleranceKib == img_size_k) {
				if (geo.ksize != img_size_k) {
					LOG_MSG("ImageLoader: image file with additional data, might not load!");
				}
				founddisk  = true;
				active     = true;
				floppytype = i;
				heads      = geo.headscyl;
				cylinders  = geo.cylcount;
				sectors    = geo.secttrack;
				break;
			}
		}
		if (!founddisk) {
			active = false;
		} else {
			incrementFDD();
		}
	}
}

#if defined(__GNUC__)
#pragma GCC diagnostic pop
#endif

void EmulatedDisk::Set_Geometry(uint32_t setHeads, uint32_t setCyl,
                             uint32_t setSect, uint32_t setSectSize)
{
	heads       = setHeads;
	cylinders   = setCyl;
	sectors     = setSect;
	sector_size = setSectSize;
	active      = true;
}

void EmulatedDisk::Get_Geometry(uint32_t* getHeads, uint32_t* getCyl,
                             uint32_t* getSect, uint32_t* getSectSize)
{
	*getHeads    = heads;
	*getCyl      = cylinders;
	*getSect     = sectors;
	*getSectSize = sector_size;
}

uint8_t EmulatedDisk::GetBiosType(void)
{
	if (!hardDrive) {
		return static_cast<uint8_t>(disk_geometry_list[floppytype].biosval);
	} else {
		return 0;
	}
}

uint32_t EmulatedDisk::getSectSize(void)
{
	return sector_size;
}

static uint8_t GetDosDriveNumber(uint8_t biosNum)
{
	switch (biosNum) {
	case 0x0: return 0x0;
	case 0x1: return 0x1;
	case 0x80: return 0x2;
	case 0x81: return 0x3;
	case 0x82: return 0x4;
	case 0x83: return 0x5;
	default: return 0x7f;
	}
}

static bool driveInactive(uint8_t driveNum)
{
	if (driveNum >= MAX_DISK_IMAGES) {
		LOG(LOG_BIOS, LOG_ERROR)("Disk %d non-existent", driveNum);
		last_status = 0x01;
		CALLBACK_SCF(true);
		return true;
	}
	if (!imageDiskList[driveNum]) {
		LOG(LOG_BIOS, LOG_ERROR)("Disk %d not active", driveNum);
		last_status = 0x01;
		CALLBACK_SCF(true);
		return true;
	}
	if (!imageDiskList[driveNum]->active) {
		LOG(LOG_BIOS, LOG_ERROR)("Disk %d not active", driveNum);
		last_status = 0x01;
		CALLBACK_SCF(true);
		return true;
	}
	return false;
}

template <typename T, size_t N>
static bool has_image(const std::array<T, N>& arr)
{
	auto to_bool = [](const T& x) { return bool(x); };
	return std::any_of(std::begin(arr), std::end(arr), to_bool);
}

static Bitu INT13_DiskHandler(void)
{
	uint16_t segat, bufptr;
	uint8_t sectbuf[512];
	uint8_t drivenum;
	Bitu t;
	last_drive            = reg_dl;
	drivenum              = GetDosDriveNumber(reg_dl);
	const bool any_images = has_image(imageDiskList);

	// unconditionally enable the interrupt flag
	CALLBACK_SIF(true);

	// drivenum = 0;
	// LOG_MSG("INT13: Function %x called on drive %x (dos drive %d)",
	// reg_ah,  reg_dl, drivenum);

	// NOTE: the 0xff error code returned in some cases is questionable;
	// 0x01 seems more correct
	switch (reg_ah) {
	case 0x0: /* Reset disk */
	{
		/* if there aren't any diskimages (so only localdrives and
		 * virtual drives) always succeed on reset disk. If there are
		 * diskimages then and only then do real checks
		 */
		if (any_images && driveInactive(drivenum)) {
			/* driveInactive sets carry flag if the specified drive
			 * is not available */
			if (is_machine_cga() || is_machine_pcjr()) {
				/* those bioses call floppy drive reset for
				 * invalid drive values */
				if (((imageDiskList[0]) && (imageDiskList[0]->active)) ||
				    ((imageDiskList[1]) &&
				     (imageDiskList[1]->active))) {
					if (!is_machine_pcjr() && reg_dl < 0x80) {
						reg_ip++;
					}
					last_status = 0x00;
					CALLBACK_SCF(false);
				}
			}
			return CBRET_NONE;
		}
		if (!is_machine_pcjr() && reg_dl < 0x80) {
			reg_ip++;
		}
		last_status = 0x00;
		CALLBACK_SCF(false);
	} break;
	case 0x1: /* Get status of last operation */

		if (last_status != 0x00) {
			reg_ah = last_status;
			CALLBACK_SCF(true);
		} else {
			reg_ah = 0x00;
			CALLBACK_SCF(false);
		}
		break;
	case 0x2: /* Read sectors */
		if (reg_al == 0) {
			reg_ah = 0x01;
			CALLBACK_SCF(true);
			return CBRET_NONE;
		}
		if (drivenum >= MAX_DISK_IMAGES || !imageDiskList[drivenum]) {
			if (drivenum >= DOS_DRIVES || !Drives[drivenum] ||
			    Drives[drivenum]->IsRemovable()) {
				reg_ah = 0x01;
				CALLBACK_SCF(true);
				return CBRET_NONE;
			}
			// Inherit the Earth cdrom and Amberstar use it as a
			// disk test
			if (((reg_dl & 0x80) == 0x80) && (reg_dh == 0) &&
			    ((reg_cl & 0x3f) == 1)) {
				if (reg_ch == 0) {
					// write some MBR data into buffer for
					// Amberstar installer
					real_writeb(SegValue(es),
					            reg_bx + 0x1be,
					            0x80); // first partition is
					                   // active
					real_writeb(SegValue(es),
					            reg_bx + 0x1c2,
					            0x06); // first partition is
					                   // FAT16B
				}
				reg_ah = 0;
				CALLBACK_SCF(false);
				return CBRET_NONE;
			}
		}
		if (driveInactive(drivenum)) {
			reg_ah = 0xff;
			CALLBACK_SCF(true);
			return CBRET_NONE;
		}

		segat  = SegValue(es);
		bufptr = reg_bx;
		for (Bitu i = 0; i < reg_al; i++) {
			last_status = imageDiskList[drivenum]->Read_Sector(
			        (uint32_t)reg_dh,
			        (uint32_t)(reg_ch | ((reg_cl & 0xc0) << 2)),
			        (uint32_t)((reg_cl & 63) + i),
			        sectbuf);
			if ((last_status != 0x00) || killRead) {
				LOG_MSG("Error in disk read");
				killRead = false;
				reg_ah   = 0x04;
				CALLBACK_SCF(true);
				return CBRET_NONE;
			}
			for (t = 0; t < 512; t++) {
				real_writeb(segat, bufptr, sectbuf[t]);
				bufptr++;
			}
		}
		reg_ah = 0x00;
		CALLBACK_SCF(false);
		break;
	case 0x3: /* Write sectors */
		if (driveInactive(drivenum)) {
			reg_ah = 0xff;
			CALLBACK_SCF(true);
			return CBRET_NONE;
		}
		bufptr = reg_bx;
		for (Bitu i = 0; i < reg_al; i++) {
			for (t = 0; t < imageDiskList[drivenum]->getSectSize(); t++) {
				sectbuf[t] = real_readb(SegValue(es), bufptr);
				bufptr++;
			}
			last_status = imageDiskList[drivenum]->Write_Sector(
			        (uint32_t)reg_dh,
			        (uint32_t)(reg_ch | ((reg_cl & 0xc0) << 2)),
			        (uint32_t)((reg_cl & 63) + i),
			        &sectbuf[0]);
			if (last_status != 0x00) {
				CALLBACK_SCF(true);
				return CBRET_NONE;
			}
		}
		reg_ah = 0x00;
		CALLBACK_SCF(false);
		break;
	case 0x04: /* Verify sectors */
		if (reg_al == 0) {
			reg_ah = 0x01;
			CALLBACK_SCF(true);
			return CBRET_NONE;
		}
		if (driveInactive(drivenum)) {
			reg_ah = last_status;
			return CBRET_NONE;
		}

		/* TODO: Finish coding this section */
		/*
		segat = SegValue(es);
		bufptr = reg_bx;
		for(i=0;i<reg_al;i++) {
		        last_status =
		imageDiskList[drivenum]->Read_Sector((uint32_t)reg_dh,
		(uint32_t)(reg_ch | ((reg_cl & 0xc0)<< 2)), (uint32_t)((reg_cl &
		63)+i), sectbuf); if(last_status != 0x00) { LOG_MSG("Error in
		disk read"); CALLBACK_SCF(true); return CBRET_NONE;
		        }
		        for(t=0;t<512;t++) {
		                real_writeb(segat,bufptr,sectbuf[t]);
		                bufptr++;
		        }
		}*/
		reg_ah = 0x00;
		// Qbix: The following codes don't match my specs. al should be
		// number of sector verified reg_al = 0x10; /* CRC verify failed
		// */ reg_al = 0x00; /* CRC verify succeeded */
		CALLBACK_SCF(false);

		break;
	case 0x05: /* Format track */
		if (driveInactive(drivenum)) {
			reg_ah = 0xff;
			CALLBACK_SCF(true);
			return CBRET_NONE;
		}
		reg_ah = 0x00;
		CALLBACK_SCF(false);
		break;
	case 0x08: /* Get drive parameters */
		if (driveInactive(drivenum)) {
			last_status = 0x07;
			reg_ah      = last_status;
			CALLBACK_SCF(true);
			return CBRET_NONE;
		}
		reg_ax = 0x00;
		reg_bl = imageDiskList[drivenum]->GetBiosType();
		uint32_t tmpheads, tmpcyl, tmpsect, tmpsize;
		imageDiskList[drivenum]->Get_Geometry(&tmpheads,
		                                      &tmpcyl,
		                                      &tmpsect,
		                                      &tmpsize);
		if (tmpcyl == 0) {
			LOG(LOG_BIOS,
			    LOG_ERROR)("INT13 DrivParm: cylinder count zero!");
		} else {
			tmpcyl--; // cylinder count -> max cylinder
		}
		if (tmpheads == 0) {
			LOG(LOG_BIOS, LOG_ERROR)("INT13 DrivParm: head count zero!");
		} else {
			tmpheads--; // head count -> max head
		}
		reg_ch = (uint8_t)(tmpcyl & 0xff);
		reg_cl = (uint8_t)(((tmpcyl >> 2) & 0xc0) | (tmpsect & 0x3f));
		reg_dh = (uint8_t)tmpheads;
		last_status = 0x00;
		if (reg_dl & 0x80) { // harddisks
			reg_dl = 0;
			if (imageDiskList[2]) {
				reg_dl++;
			}
			if (imageDiskList[3]) {
				reg_dl++;
			}
		} else { // floppy disks
			reg_dl = 0;
			if (imageDiskList[0]) {
				reg_dl++;
			}
			if (imageDiskList[1]) {
				reg_dl++;
			}
		}
		CALLBACK_SCF(false);
		break;
	case 0x11: /* Recalibrate drive */
		reg_ah = 0x00;
		CALLBACK_SCF(false);
		break;
	case 0x15: /* Get disk type */
		/* Korean Powerdolls uses this to detect harddrives */
		LOG(LOG_BIOS, LOG_WARN)("INT13: Get disktype used!");
		if (any_images) {
			if (driveInactive(drivenum)) {
				last_status = 0x07;
				reg_ah      = last_status;
				CALLBACK_SCF(true);
				return CBRET_NONE;
			}

			uint32_t tmpheads, tmpcyl, tmpsect, tmpsize;
			imageDiskList[drivenum]->Get_Geometry(&tmpheads,
			                                      &tmpcyl,
			                                      &tmpsect,
			                                      &tmpsize);
			// Store intermediate calculations in 64-bit to avoid
			// accidental integer overflow on temporary value:
			uint64_t largesize = tmpheads;
			largesize *= tmpcyl;
			largesize *= tmpsect;
			largesize *= tmpsize;
			const auto ts = static_cast<uint32_t>(largesize / 512);

			reg_ah = (drivenum < 2) ? 1 : 3; // With 2 for floppy
			                                 // MSDOS starts calling
			                                 // int 13 ah 16
			if (reg_ah == 3) {
				reg_cx = static_cast<uint16_t>(ts >> 16);
				reg_dx = static_cast<uint16_t>(ts & 0xffff);
			}
			CALLBACK_SCF(false);
		} else {
			if (drivenum < DOS_DRIVES &&
			    (Drives[drivenum] != nullptr || drivenum < 2)) {
				if (drivenum < 2) {
					// TODO use actual size (using 1.44 for
					// now).
					reg_ah = 0x1; // type
					              //					reg_cx
					//= 0; 					reg_dx = 2880; //Only set size
					//for harddrives.
				} else {
					// TODO use actual size (using 105 mb
					// for now).
					reg_ah = 0x3; // type
					reg_cx = 3;
					reg_dx = 0x4800;
				}
				CALLBACK_SCF(false);
			} else {
				LOG(LOG_BIOS, LOG_WARN)(
				        "INT13: no images, but invalid drive for call 15");
				reg_ah = 0xff;
				CALLBACK_SCF(true);
			}
		}
		break;
	case 0x17: /* Set disk type for format */
		/* Pirates! needs this to load */
		killRead = true;
		reg_ah   = 0x00;
		CALLBACK_SCF(false);
		break;
	default:
		LOG(LOG_BIOS,
		    LOG_ERROR)("INT13: Function %x called on drive %x (dos drive %d)",
		               reg_ah,
		               reg_dl,
		               drivenum);
		reg_ah = 0xff;
		CALLBACK_SCF(true);
	}
	return CBRET_NONE;
}

void BIOS_SetupDisks(void)
{
	/* TODO Start the time correctly */
	call_int13 = CALLBACK_Allocate();
	CALLBACK_Setup(call_int13, &INT13_DiskHandler, CB_INT13, "Int 13 Bios disk");
	RealSetVec(0x13, CALLBACK_RealPointer(call_int13));

	// Clean any the numbered images
	imageDiskList.fill(nullptr);

	// Clear any raw disk images
	diskSwap.fill(nullptr);

	diskparm0    = CALLBACK_Allocate();
	diskparm1    = CALLBACK_Allocate();
	swapPosition = 0;

	RealSetVec(0x41, CALLBACK_RealPointer(diskparm0));
	RealSetVec(0x46, CALLBACK_RealPointer(diskparm1));

	PhysPt dp0physaddr = CALLBACK_PhysPointer(diskparm0);
	PhysPt dp1physaddr = CALLBACK_PhysPointer(diskparm1);
	for (int i = 0; i < 16; i++) {
		phys_writeb(dp0physaddr + i, 0);
		phys_writeb(dp1physaddr + i, 0);
	}

	imgDTASeg = 0;

	/* Setup the Bios Area */
	mem_writeb(BIOS_HARDDISK_COUNT, 2);

	MAPPER_AddHandler(swapInNextDisk, SDL_SCANCODE_F4, PRIMARY_MOD, "swapimg", "Swap Image");
	killRead           = false;
	swapping_requested = false;
}
