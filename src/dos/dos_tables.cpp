// SPDX-FileCopyrightText:  2021-2025 The DOSBox Staging Team
// SPDX-FileCopyrightText:  2002-2021 The DOSBox Team
// SPDX-License-Identifier: GPL-2.0-or-later

#include <algorithm>
#include <bit>

#include "cpu/callback.h"
#include "dos.h"
#include "dosbox.h"
#include "drives.h"
#include "hardware/memory.h"
#include "utils/math_utils.h"

#ifdef _MSC_VER
#pragma pack(1)
#endif
struct DOS_TableCase {	
	uint16_t size;
	uint8_t chars[256];
}
GCC_ATTRIBUTE (packed);
#ifdef _MSC_VER
#pragma pack ()
#endif

RealPt DOS_TableUpCase;
RealPt DOS_TableLowCase;

static callback_number_t call_casemap = 0;

static uint16_t dos_memseg=DOS_PRIVATE_SEGMENT;

uint16_t DOS_GetMemory(uint16_t pages) {
	if ((Bitu)pages+(Bitu)dos_memseg>=DOS_PRIVATE_SEGMENT_END) {
		E_Exit("DOS:Not enough memory for internal tables");
	}
	uint16_t page=dos_memseg;
	dos_memseg+=pages;
	return page;
}

void DOS_FreeTableMemory()
{
	dos_memseg = DOS_PRIVATE_SEGMENT;
}

static Bitu DOS_CaseMapFunc(void) {
	//LOG(LOG_DOSMISC,LOG_ERROR)("Case map routine called : %c",reg_al);
	return CBRET_NONE;
}

static uint8_t country_info[0x22] = {
/* Date format      */  0x00, 0x00,
/* Currencystring   */  0x24, 0x00, 0x00, 0x00, 0x00,
/* Thousands sep    */  0x2c, 0x00,
/* Decimal sep      */  0x2e, 0x00,
/* Date sep         */  0x2d, 0x00,
/* time sep         */  0x3a, 0x00,
/* currency form    */  0x00,
/* digits after dec */  0x02,
/* Time format      */  0x00,
/* Casemap          */  0x00, 0x00, 0x00, 0x00,
/* Data sep         */  0x2c, 0x00,
/* Reservered 5     */  0x00, 0x00, 0x00, 0x00, 0x00,
/* Reservered 5     */  0x00, 0x00, 0x00, 0x00, 0x00
};

struct VolumeLayout {
	uint32_t bytes_per_sector    = 0;
	uint32_t sectors_per_cluster = 0;
	uint32_t reserved_sectors    = 0;
	uint32_t num_fats            = 0;
	uint32_t root_entries        = 0;
	uint32_t sectors_per_fat     = 0;
	uint32_t num_clusters        = 0;
};

static VolumeLayout get_volume_layout(DOS_Drive& drive)
{
	if (const auto fat_drive = dynamic_cast<const fatDrive*>(&drive)) {
		const auto& boot_sector = fat_drive->GetBootSector();

		return {.bytes_per_sector    = boot_sector.bytespersector,
		        .sectors_per_cluster = boot_sector.sectorspercluster,
		        .reserved_sectors    = boot_sector.reservedsectors,
		        .num_fats            = boot_sector.fatcopies,
		        .root_entries        = boot_sector.rootdirentries,
		        .sectors_per_fat     = boot_sector.sectorsperfat,
		        .num_clusters        = fat_drive->GetClusterCount()};
	}

	// The other drives have no FAT, so describe a FAT volume of the same
	// size
	uint16_t bytes_per_sector   = 0;
	uint8_t sectors_per_cluster = 0;
	uint16_t num_clusters       = 0;
	uint16_t free_clusters      = 0;

	drive.AllocationInfo(&bytes_per_sector,
	                     &sectors_per_cluster,
	                     &num_clusters,
	                     &free_clusters);

	constexpr uint32_t MaxSectorsPerCluster = 128;
	constexpr uint32_t MaxFat12Clusters     = 4084;
	constexpr uint32_t MaxFat16Clusters     = 65524;

	// MOUNT accepts sizes that end up as zero, so avoid dividing by them
	const auto drive_sectors_per_cluster = std::max<uint32_t>(sectors_per_cluster,
	                                                          1);

	// MOUNT accepts any cluster size, but FAT volumes need a power of two.
	// Keep the total size the same by adjusting the number of clusters.
	const auto fat_sectors_per_cluster = std::min(
	        std::bit_ceil(drive_sectors_per_cluster), MaxSectorsPerCluster);

	const auto total_sectors = num_clusters * drive_sectors_per_cluster;

	const auto fat_clusters = std::min(total_sectors / fat_sectors_per_cluster,
	                                   MaxFat16Clusters);

	VolumeLayout layout = {.bytes_per_sector = std::max<uint32_t>(bytes_per_sector,
	                                                              1),
	                       .sectors_per_cluster = fat_sectors_per_cluster,
	                       .reserved_sectors    = 1,
	                       .num_fats            = 2,
	                       .root_entries        = 512,
	                       .num_clusters        = fat_clusters};

	const auto bits_per_entry = (fat_clusters <= MaxFat12Clusters) ? 12 : 16;

	// The first two FAT entries are reserved
	const auto fat_bits = (layout.num_clusters + 2) * bits_per_entry;

	layout.sectors_per_fat = ceil_udivide(fat_bits, layout.bytes_per_sector * 8);

	return layout;
}

static uint8_t get_media_id(DOS_Drive& drive)
{
	// All floppy images are mounted with the media byte of 1.44 MB disks,
	// so prefer the media descriptor of the actual volume
	if (const auto fat_drive = dynamic_cast<const fatDrive*>(&drive)) {
		const auto media_id = fat_drive->GetBootSector().mediadescriptor;

		if (media_id == 0xf0 || media_id >= 0xf8) {
			return media_id;
		}
	}
	return drive.GetMediaByte();
}

// Uses physical writes because disks can be swapped at any time, even when a
// program has enabled paging
static void write_drive_parameter_block(const uint8_t drive_num, const RealPt next)
{
	const auto block = RealToPhysical(DOS_GetDriveParameterBlock(drive_num));

	for (size_t i = 0; i < sizeof(sDPB); ++i) {
		phys_writeb(block + i, 0);
	}
	phys_writeb(block + offsetof(sDPB, drive), drive_num);
	phys_writeb(block + offsetof(sDPB, unit), drive_num);
	phys_writed(block + offsetof(sDPB, device_header), 0xffffffff);
	phys_writed(block + offsetof(sDPB, next), next);
	phys_writew(block + offsetof(sDPB, free_clusters), 0xffff);

	const auto& drive = Drives.at(drive_num);
	if (!drive) {
		return;
	}

	constexpr uint32_t DirEntrySize = 32;

	const auto layout       = get_volume_layout(*drive);
	const auto cluster_mask = layout.sectors_per_cluster - 1;

	const auto first_root_sector = layout.reserved_sectors +
	                               layout.num_fats * layout.sectors_per_fat;

	const auto first_data_sector = first_root_sector +
	                               ceil_udivide(layout.root_entries * DirEntrySize,
	                                            layout.bytes_per_sector);

	// Cluster numbers start at 2
	const auto max_cluster = std::min<uint32_t>(layout.num_clusters + 1, 0xffff);

	phys_writew(block + offsetof(sDPB, bytes_per_sector), layout.bytes_per_sector);
	phys_writeb(block + offsetof(sDPB, cluster_mask), cluster_mask);
	phys_writeb(block + offsetof(sDPB, cluster_shift),
	            std::bit_width(cluster_mask));
	phys_writew(block + offsetof(sDPB, reserved_sectors), layout.reserved_sectors);
	phys_writeb(block + offsetof(sDPB, num_fats), layout.num_fats);
	phys_writew(block + offsetof(sDPB, root_entries), layout.root_entries);
	phys_writew(block + offsetof(sDPB, first_data_sector), first_data_sector);
	phys_writew(block + offsetof(sDPB, max_cluster), max_cluster);
	phys_writew(block + offsetof(sDPB, sectors_per_fat), layout.sectors_per_fat);
	phys_writew(block + offsetof(sDPB, first_root_sector), first_root_sector);
	phys_writeb(block + offsetof(sDPB, media_id), get_media_id(*drive));
}

RealPt DOS_GetDriveParameterBlock(const uint8_t drive)
{
	return RealMake(dos.tables.dpb, drive * sizeof(sDPB));
}

void DOS_UpdateDriveParameterBlocks()
{
	// The memory of the blocks belongs to the guest OS once it has booted
	if (DOS_IsGuestOsBooted()) {
		return;
	}

	constexpr RealPt EndOfChain = 0xffffffff;

	auto first = EndOfChain;

	for (auto i = DOS_DRIVES - 1; i >= 0; --i) {
		const auto drive_num = static_cast<uint8_t>(i);
		write_drive_parameter_block(drive_num, first);

		// CD-ROM drives are handled by MSCDEX, so they aren't block
		// devices
		const auto& drive = Drives.at(drive_num);
		if (drive && !drive->IsRemovable()) {
			first = DOS_GetDriveParameterBlock(drive_num);
		}
	}

	// The list of lists starts with the pointer to the first block
	phys_writed(RealToPhysical(dos_infoblock.GetPointer()), first);
}

void DOS_SetupTables(void)
{
	uint16_t seg;
	Bitu i;
	dos.tables.tempdta=RealMake(DOS_GetMemory(4),0);
	dos.tables.tempdta_fcbdelete=RealMake(DOS_GetMemory(4),0);
	/* Create the DOS Info Block */
	dos_infoblock.SetLocation(DOS_INFOBLOCK_SEG); //c2woody
   
	/* create SDA */
	DOS_SDA(DOS_SDA_SEG,0).Init();

	/* Some weird files >20 detection routine */
	/* Possibly obselete when SFT is properly handled */
	real_writed(DOS_CONSTRING_SEG,0x0a,0x204e4f43);
	real_writed(DOS_CONSTRING_SEG,0x1a,0x204e4f43);
	real_writed(DOS_CONSTRING_SEG,0x2a,0x204e4f43);

	/* create a CON device driver */
	seg=DOS_CONDRV_SEG;
 	real_writed(seg,0x00,0xffffffff);	// next ptr
 	real_writew(seg,0x04,0x8013);		// attributes
  	real_writed(seg,0x06,0xffffffff);	// strategy routine
  	real_writed(seg,0x0a,0x204e4f43);	// driver name
  	real_writed(seg,0x0e,0x20202020);	// driver name
	dos_infoblock.SetDeviceChainStart(RealMake(seg,0));
   
	/* Create a fake Current Directory Structure */
	seg=DOS_CDS_SEG;
	real_writed(seg,0x00,0x005c3a43);
	dos_infoblock.SetCurDirStruct(RealMake(seg,0));



	/* Allocate DCBS DOUBLE BYTE CHARACTER SET LEAD-BYTE TABLE */
	dos.tables.dbcs=RealMake(DOS_GetMemory(12),0);
	mem_writed(RealToPhysical(dos.tables.dbcs),0); //empty table
	/* FILENAME CHARACTER TABLE */
	dos.tables.filenamechar=RealMake(DOS_GetMemory(2),0);
	mem_writew(RealToPhysical(dos.tables.filenamechar)+0x00,0x16);
	mem_writeb(RealToPhysical(dos.tables.filenamechar)+0x02,0x01);
	mem_writeb(RealToPhysical(dos.tables.filenamechar)+0x03,0x00);	// allowed chars from
	mem_writeb(RealToPhysical(dos.tables.filenamechar)+0x04,0xff);	// ...to
	mem_writeb(RealToPhysical(dos.tables.filenamechar)+0x05,0x00);
	mem_writeb(RealToPhysical(dos.tables.filenamechar)+0x06,0x00);	// excluded chars from
	mem_writeb(RealToPhysical(dos.tables.filenamechar)+0x07,0x20);	// ...to
	mem_writeb(RealToPhysical(dos.tables.filenamechar)+0x08,0x02);
	mem_writeb(RealToPhysical(dos.tables.filenamechar)+0x09,0x0e);	// number of illegal separators
	mem_writeb(RealToPhysical(dos.tables.filenamechar)+0x0a,0x2e);
	mem_writeb(RealToPhysical(dos.tables.filenamechar)+0x0b,0x22);
	mem_writeb(RealToPhysical(dos.tables.filenamechar)+0x0c,0x2f);
	mem_writeb(RealToPhysical(dos.tables.filenamechar)+0x0d,0x5c);
	mem_writeb(RealToPhysical(dos.tables.filenamechar)+0x0e,0x5b);
	mem_writeb(RealToPhysical(dos.tables.filenamechar)+0x0f,0x5d);
	mem_writeb(RealToPhysical(dos.tables.filenamechar)+0x10,0x3a);
	mem_writeb(RealToPhysical(dos.tables.filenamechar)+0x11,0x7c);
	mem_writeb(RealToPhysical(dos.tables.filenamechar)+0x12,0x3c);
	mem_writeb(RealToPhysical(dos.tables.filenamechar)+0x13,0x3e);
	mem_writeb(RealToPhysical(dos.tables.filenamechar)+0x14,0x2b);
	mem_writeb(RealToPhysical(dos.tables.filenamechar)+0x15,0x3d);
	mem_writeb(RealToPhysical(dos.tables.filenamechar)+0x16,0x3b);
	mem_writeb(RealToPhysical(dos.tables.filenamechar)+0x17,0x2c);
	/* COLLATING SEQUENCE TABLE + UPCASE TABLE*/
	// 256 bytes for col table, 128 for upcase, 4 for number of entries
	dos.tables.collatingseq=RealMake(DOS_GetMemory(25),0);
	mem_writew(RealToPhysical(dos.tables.collatingseq),0x100);
	for (i=0; i<256; i++) mem_writeb(RealToPhysical(dos.tables.collatingseq)+i+2,i);
	dos.tables.upcase=dos.tables.collatingseq+258;
	mem_writew(RealToPhysical(dos.tables.upcase),0x80);
	for (i=0; i<128; i++) mem_writeb(RealToPhysical(dos.tables.upcase)+i+2,0x80+i);
 

	/* Create a fake FCB SFT */
	seg=DOS_GetMemory(4);
	real_writed(seg,0,0xffffffff);		//Last File Table
	real_writew(seg,4,100);				//File Table supports 100 files
	dos_infoblock.SetFCBTable(RealMake(seg,0));

	dos.tables.dpb = DOS_GetMemory(ceil_udivide(DOS_DRIVES * sizeof(sDPB), 16u));
	DOS_UpdateDriveParameterBlocks();

	/* Create Device command packet area */
	dos.dcp = DOS_GetMemory(3);

	/* Create a fake disk buffer head */
	seg=DOS_GetMemory(6);
	for (Bitu ct=0; ct<0x20; ct++) real_writeb(seg,ct,0);
	real_writew(seg,0x00,0xffff);		// forward ptr
	real_writew(seg,0x02,0xffff);		// backward ptr
	real_writeb(seg,0x04,0xff);			// not in use
	real_writeb(seg,0x0a,0x01);			// number of FATs
	real_writed(seg,0x0d,0xffffffff);	// pointer to DPB
	dos_infoblock.SetDiskBufferHeadPt(RealMake(seg,0));

	/* Set buffers to a nice value */
	dos_infoblock.SetBuffers(50,50);

	/* case map routine INT 0x21 0x38 */
	call_casemap = CALLBACK_Allocate();
	CALLBACK_Setup(call_casemap,DOS_CaseMapFunc,CB_RETF,"DOS CaseMap");
	/* Add it to country structure */
	host_writed(country_info + 0x12, CALLBACK_RealPointer(call_casemap));
	dos.tables.country=country_info;

	// Allocate a fake SFT table for use by DOS_MultiplexFunctions() ax = 0x1216
	constexpr int BytesPerPage = 16;
	constexpr int TotalBytes = SftHeaderSize + (SftEntrySize * FakeSftEntries);
	constexpr int NumPages = (TotalBytes / BytesPerPage) + std::min(TotalBytes % BytesPerPage, 1);

	const auto fake_sft_segment = DOS_GetMemory(NumPages);

	real_writed(fake_sft_segment, SftNextTableOffset, SftEndPointer);
	real_writeb(fake_sft_segment, SftNumberOfFilesOffset, FakeSftEntries);

	fake_sft_table = RealMake(fake_sft_segment, 0);
}
