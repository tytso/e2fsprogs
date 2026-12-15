/*
 * tst_dir.c --- unit tests for directory, symlink, and pathname operations
 *               (newdir.c, dirblock.c, dir_iterate.c, mkdir.c, expanddir.c,
 *                link.c, unlink.c, lookup.c, symlink.c, namei.c,
 *                get_pathname.c)
 *
 * %Begin-Header%
 * This file may be redistributed under the terms of the GNU Library
 * General Public License, version 2.
 * %End-Header%
 */

#include "config.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#ifdef HAVE_ERRNO_H
#include <errno.h>
#endif

#include "ext2_fs.h"
#include "ext2fs.h"
#include "ext2fsP.h"

static int test_count;
static int fail_count;

#define CHECK(cond, msg) do { \
	test_count++; \
	if (!(cond)) { \
		fprintf(stderr, "FAIL [%s:%d]: %s\n", __FILE__, __LINE__, msg); \
		fail_count++; \
	} \
} while (0)

#define CHECK_RC(rc, expected, msg) do { \
	errcode_t _rc = (rc); \
	errcode_t _exp = (expected); \
	test_count++; \
	if (_rc != _exp) { \
		fprintf(stderr, "FAIL [%s:%d]: %s (got %ld, expected %ld)\n", \
			__FILE__, __LINE__, msg, (long) _rc, (long) _exp); \
		fail_count++; \
	} \
} while (0)

/*
 * In-memory I/O manager so directory/symlink blocks persist in RAM.
 */
static unsigned char *mem_disk;
static unsigned long long mem_disk_size;
static io_manager mem_io_manager;

static errcode_t mem_open(const char *name, int flags EXT2FS_ATTR((unused)),
			  io_channel *channel)
{
	io_channel	io = NULL;
	errcode_t	retval;

	if (!name)
		return EXT2_ET_BAD_DEVICE_NAME;
	retval = ext2fs_get_memzero(sizeof(struct struct_io_channel), &io);
	if (retval)
		return retval;
	io->magic = EXT2_ET_MAGIC_IO_CHANNEL;
	io->manager = mem_io_manager;
	retval = ext2fs_get_mem(strlen(name) + 1, &io->name);
	if (retval) {
		ext2fs_free_mem(&io);
		return retval;
	}
	strcpy(io->name, name);
	io->block_size = 1024;
	io->refcount = 1;
	*channel = io;
	return 0;
}

static errcode_t mem_close(io_channel channel)
{
	EXT2_CHECK_MAGIC(channel, EXT2_ET_MAGIC_IO_CHANNEL);
	if (--channel->refcount > 0)
		return 0;
	if (channel->name)
		ext2fs_free_mem(&channel->name);
	ext2fs_free_mem(&channel);
	return 0;
}

static errcode_t mem_set_blksize(io_channel channel, int blksize)
{
	EXT2_CHECK_MAGIC(channel, EXT2_ET_MAGIC_IO_CHANNEL);
	channel->block_size = blksize;
	return 0;
}

static errcode_t mem_read_blk64(io_channel channel, unsigned long long block,
				int count, void *buf)
{
	size_t			size;
	unsigned long long	offset;

	EXT2_CHECK_MAGIC(channel, EXT2_ET_MAGIC_IO_CHANNEL);
	size = (count < 0) ? (size_t) (-count) :
		(size_t) count * channel->block_size;
	offset = block * channel->block_size;
	if (!mem_disk || offset >= mem_disk_size) {
		memset(buf, 0, size);
		return 0;
	}
	if (offset + size > mem_disk_size) {
		size_t avail = (size_t) (mem_disk_size - offset);

		memcpy(buf, mem_disk + offset, avail);
		memset((char *) buf + avail, 0, size - avail);
		return 0;
	}
	memcpy(buf, mem_disk + offset, size);
	return 0;
}

static errcode_t mem_write_blk64(io_channel channel, unsigned long long block,
				 int count, const void *buf)
{
	size_t			size;
	unsigned long long	offset;

	EXT2_CHECK_MAGIC(channel, EXT2_ET_MAGIC_IO_CHANNEL);
	size = (count < 0) ? (size_t) (-count) :
		(size_t) count * channel->block_size;
	offset = block * channel->block_size;
	if (!mem_disk || offset + size > mem_disk_size)
		return EXT2_ET_LLSEEK_FAILED;
	memcpy(mem_disk + offset, buf, size);
	return 0;
}

static errcode_t mem_read_blk(io_channel channel, unsigned long block,
			      int count, void *buf)
{
	return mem_read_blk64(channel, block, count, buf);
}

static errcode_t mem_write_blk(io_channel channel, unsigned long block,
			       int count, const void *buf)
{
	return mem_write_blk64(channel, block, count, buf);
}

static errcode_t mem_flush(io_channel channel)
{
	EXT2_CHECK_MAGIC(channel, EXT2_ET_MAGIC_IO_CHANNEL);
	return 0;
}

static struct struct_io_manager struct_mem_manager = {
	.magic		= EXT2_ET_MAGIC_IO_MANAGER,
	.name		= "In-memory test I/O Manager",
	.open		= mem_open,
	.close		= mem_close,
	.set_blksize	= mem_set_blksize,
	.read_blk	= mem_read_blk,
	.write_blk	= mem_write_blk,
	.flush		= mem_flush,
	.read_blk64	= mem_read_blk64,
	.write_blk64	= mem_write_blk64,
};

static io_manager mem_io_manager = &struct_mem_manager;

static ext2_filsys setup_fs(unsigned int blocksize, unsigned int blocks,
			    unsigned int inodes, unsigned int inode_size,
			    __u32 feat_compat, __u32 feat_incompat,
			    __u32 feat_ro_compat)
{
	ext2_filsys		fs = NULL;
	struct ext2_super_block	param;
	errcode_t		retval;
	unsigned int		log_bs = 0, tmp = blocksize >> 10;

	while (tmp > 1) {
		log_bs++;
		tmp >>= 1;
	}
	mem_disk_size = (unsigned long long) blocks * blocksize;
	retval = ext2fs_get_memzero((size_t) mem_disk_size, &mem_disk);
	if (retval) {
		com_err("setup_fs", retval, "allocating mem_disk");
		exit(1);
	}

	memset(&param, 0, sizeof(param));
	ext2fs_blocks_count_set(&param, blocks);
	param.s_inodes_count = inodes;
	param.s_log_block_size = log_bs;
	param.s_log_cluster_size = log_bs;
	param.s_rev_level = EXT2_DYNAMIC_REV;
	param.s_inode_size = inode_size;
	param.s_feature_compat = feat_compat;
	param.s_feature_incompat = feat_incompat;
	param.s_feature_ro_compat = feat_ro_compat;
	if (feat_ro_compat & EXT4_FEATURE_RO_COMPAT_METADATA_CSUM)
		param.s_checksum_type = EXT2_CRC32C_CHKSUM;

	retval = ext2fs_initialize("test fs",
				   EXT2_FLAG_RW | EXT2_FLAG_64BITS |
				   EXT2_FLAG_EXCLUSIVE,
				   &param, mem_io_manager, &fs);
	if (retval) {
		com_err("setup_fs", retval, "initializing fs");
		exit(1);
	}
	retval = ext2fs_allocate_tables(fs);
	if (retval) {
		com_err("setup_fs", retval, "allocating tables");
		exit(1);
	}
	retval = ext2fs_mkdir(fs, EXT2_ROOT_INO, EXT2_ROOT_INO, 0);
	if (retval) {
		com_err("setup_fs", retval, "creating root dir");
		exit(1);
	}
	return fs;
}

static void teardown_fs(ext2_filsys *fs)
{
	ext2fs_zero_blocks2(NULL, 0, 0, NULL, NULL);
	if (*fs)
		ext2fs_close_free(fs);
	if (mem_disk)
		ext2fs_free_mem(&mem_disk);
	mem_disk_size = 0;
}

static ext2_ino_t alloc_reg_inode(ext2_filsys fs)
{
	ext2_ino_t		ino = 0;
	struct ext2_inode	inode;
	errcode_t		retval;

	retval = ext2fs_new_inode(fs, EXT2_ROOT_INO, LINUX_S_IFREG | 0644,
				  0, &ino);
	if (retval)
		return 0;
	ext2fs_inode_alloc_stats2(fs, ino, +1, 0);
	memset(&inode, 0, sizeof(inode));
	inode.i_mode = LINUX_S_IFREG | 0644;
	inode.i_links_count = 1;
	if (ext2fs_write_new_inode(fs, ino, &inode))
		return 0;
	return ino;
}

/*
 * Suite 1: ext2fs_get_rec_len / ext2fs_set_rec_len, ext2fs_new_dir_block,
 *          ext2fs_new_dir_inline_data, and ext2fs_read/write_dir_block*.
 */
static void test_dirblock_and_reclen(void)
{
	ext2_filsys		fs, fs_nocsum;
	struct ext2_dir_entry	de;
	unsigned int		rec_len = 0, saved_bs;
	char			*blkbuf = NULL, *readbuf = NULL;
	__u32			iblock[15];
	blk64_t			blk = 0;

	fs = setup_fs(1024, 512, 128, 256,
		      EXT2_FEATURE_COMPAT_EXT_ATTR,
		      EXT3_FEATURE_INCOMPAT_EXTENTS |
		      EXT2_FEATURE_INCOMPAT_FILETYPE,
		      EXT4_FEATURE_RO_COMPAT_METADATA_CSUM);

	/* Standard rec_len encoding and validation */
	memset(&de, 0, sizeof(de));
	CHECK_RC(ext2fs_set_rec_len(fs, 13, &de), EINVAL,
		 "unaligned rec_len rejected");
	CHECK_RC(ext2fs_set_rec_len(fs, 2048, &de), EINVAL,
		 "rec_len > blocksize rejected");
	CHECK_RC(ext2fs_set_rec_len(fs, 24, &de), 0, "set_rec_len 24");
	CHECK_RC(ext2fs_get_rec_len(fs, &de, &rec_len), 0, "get_rec_len 24");
	CHECK(rec_len == 24 && de.rec_len == 24, "24B rec_len roundtrip");

	/* 64 KiB and 128 KiB blocksize rec_len encoding */
	saved_bs = fs->blocksize;
	fs->blocksize = 65536;
	CHECK_RC(ext2fs_set_rec_len(fs, 65536, &de), 0, "set 64KiB rec_len");
	CHECK(de.rec_len == 0xffff, "64KiB encoded as 0xffff");
	CHECK_RC(ext2fs_get_rec_len(fs, &de, &rec_len), 0, "get 64KiB");
	CHECK(rec_len == 65536, "0xffff decoded to 65536");
	de.rec_len = 0;
	CHECK_RC(ext2fs_get_rec_len(fs, &de, &rec_len), 0, "get 0 on 64KiB");
	CHECK(rec_len == 65536, "0 decoded to 65536");

	fs->blocksize = 131072;
	CHECK_RC(ext2fs_set_rec_len(fs, 131072, &de), 0, "set 128KiB full");
	CHECK(de.rec_len == 0, "128KiB full encoded as 0");
	CHECK_RC(ext2fs_set_rec_len(fs, 65540, &de), 0, "set 65540 on 128KiB");
	CHECK_RC(ext2fs_get_rec_len(fs, &de, &rec_len), 0, "get 65540");
	CHECK(rec_len == 65540, "65540 high-bit encoding roundtrip");

	fs->blocksize = 524288;
	CHECK_RC(ext2fs_set_rec_len(fs, 12, &de), EINVAL,
		 "blocksize > 256KiB rejected");
	fs->blocksize = saved_bs;

	/* ext2fs_new_dir_inline_data */
	memset(iblock, 0, sizeof(iblock));
	CHECK_RC(ext2fs_new_dir_inline_data(fs, 15, EXT2_ROOT_INO, iblock), 0,
		 "ext2fs_new_dir_inline_data");
	CHECK(ext2fs_le32_to_cpu(iblock[0]) == EXT2_ROOT_INO,
	      "inline parent_ino stored in iblock[0]");

	/* ext2fs_new_dir_block (empty vs. dot/dotdot) & dirblock4 csums */
	CHECK_RC(ext2fs_new_dir_block(fs, 0, 0, &blkbuf), 0,
		 "new_dir_block empty");
	CHECK(ext2fs_dirent_has_tail(fs, (struct ext2_dir_entry *) blkbuf),
	      "empty new_dir_block has metadata_csum tail");
	ext2fs_free_mem(&blkbuf);

	CHECK_RC(ext2fs_new_dir_block(fs, EXT2_ROOT_INO, EXT2_ROOT_INO,
				      &blkbuf), 0, "new_dir_block dot/dotdot");
	CHECK_RC(ext2fs_new_block2(fs, 0, NULL, &blk), 0, "alloc dir blk");
	ext2fs_block_alloc_stats2(fs, blk, +1);
	CHECK_RC(ext2fs_write_dir_block4(fs, blk, blkbuf, 0, EXT2_ROOT_INO), 0,
		 "write_dir_block4");

	CHECK_RC(ext2fs_get_mem(fs->blocksize, &readbuf), 0, "alloc readbuf");
	CHECK_RC(ext2fs_read_dir_block4(fs, blk, readbuf, 0, EXT2_ROOT_INO), 0,
		 "read_dir_block4 valid csum");
	CHECK(memcmp(blkbuf, readbuf, fs->blocksize - 4) == 0,
	      "dirblock content preserved");

	/*
	 * Flip a byte on disk and verify EXT2_ET_DIR_CSUM_INVALID.  Read the
	 * block raw before writing it back raw: what ext2fs_read_dir_block4()
	 * returned is in CPU byte order, which is not the on-disk format on
	 * big-endian hosts.
	 */
	CHECK_RC(io_channel_read_blk64(fs->io, blk, 1, readbuf), 0,
		 "read raw dir block");
	readbuf[8] ^= 0x01;
	CHECK_RC(io_channel_write_blk64(fs->io, blk, 1, readbuf), 0,
		 "corrupt raw dir block");
	CHECK_RC(ext2fs_read_dir_block4(fs, blk, readbuf, 0, EXT2_ROOT_INO),
		 EXT2_ET_DIR_CSUM_INVALID, "corrupt dir csum detected");
	fs->flags |= EXT2_FLAG_IGNORE_CSUM_ERRORS;
	CHECK_RC(ext2fs_read_dir_block4(fs, blk, readbuf, 0, EXT2_ROOT_INO), 0,
		 "IGNORE_CSUM_ERRORS bypasses csum failure");
	fs->flags &= ~EXT2_FLAG_IGNORE_CSUM_ERRORS;

	ext2fs_free_mem(&readbuf);
	ext2fs_free_mem(&blkbuf);
	teardown_fs(&fs);

	/* Legacy read_dir_block / write_dir_block wrappers on non-csum fs */
	fs_nocsum = setup_fs(1024, 256, 64, 128, 0,
			     EXT2_FEATURE_INCOMPAT_FILETYPE, 0);
	CHECK_RC(ext2fs_new_dir_block(fs_nocsum, 0, 0, &blkbuf), 0,
		 "new_dir_block nocsum");
	CHECK_RC(ext2fs_new_block2(fs_nocsum, 0, NULL, &blk), 0,
		 "alloc blk nocsum");
	CHECK_RC(ext2fs_write_dir_block(fs_nocsum, (blk_t) blk, blkbuf), 0,
		 "ext2fs_write_dir_block");
	CHECK_RC(ext2fs_get_mem(fs_nocsum->blocksize, &readbuf), 0,
		 "alloc readbuf nocsum");
	CHECK_RC(ext2fs_read_dir_block(fs_nocsum, (blk_t) blk, readbuf), 0,
		 "ext2fs_read_dir_block");
	CHECK(memcmp(blkbuf, readbuf, fs_nocsum->blocksize) == 0,
	      "legacy dirblock roundtrip");
	ext2fs_free_mem(&readbuf);
	ext2fs_free_mem(&blkbuf);
	teardown_fs(&fs_nocsum);

	printf("  test_dirblock_and_reclen: ok\n");
}

/*
 * Suite 2: ext2fs_mkdir, ext2fs_mkdir2, and ext2fs_expand_dir.
 */
static void test_mkdir_and_expanddir(void)
{
	ext2_filsys		fs;
	ext2_ino_t		sub1 = 0, sub_dup = 0, reg_ino, inl_sub = 0;
	struct ext2_inode	inode, root_inode;
	ext2fs_block_bitmap	saved_bmap;
	blk64_t			free_before;

	fs = setup_fs(1024, 512, 128, 256,
		      EXT2_FEATURE_COMPAT_EXT_ATTR,
		      EXT3_FEATURE_INCOMPAT_EXTENTS |
		      EXT2_FEATURE_INCOMPAT_FILETYPE,
		      EXT4_FEATURE_RO_COMPAT_METADATA_CSUM);

	CHECK_RC(ext2fs_mkdir2(fs, EXT2_ROOT_INO, 0, EXT2_NODUMP_FL, 0,
			       "alpha", &sub1), 0, "mkdir2 alpha");
	CHECK(sub1 >= EXT2_FIRST_INO(fs->super), "ret_ino populated");
	CHECK_RC(ext2fs_read_inode(fs, sub1, &inode), 0, "read alpha inode");
	CHECK(LINUX_S_ISDIR(inode.i_mode), "alpha is directory");
	CHECK((inode.i_flags & EXT2_NODUMP_FL) != 0, "mkdir2 flags applied");
	CHECK(inode.i_links_count == 2, "alpha links_count == 2");
	CHECK_RC(ext2fs_read_inode(fs, EXT2_ROOT_INO, &root_inode), 0,
		 "read root inode");
	CHECK(root_inode.i_links_count == 3, "parent links_count incremented");

	/* Duplicate mkdir returns EXT2_ET_DIR_EXISTS and rolls back stats */
	free_before = ext2fs_free_blocks_count(fs->super);
	CHECK_RC(ext2fs_mkdir2(fs, EXT2_ROOT_INO, 0, 0, 0, "alpha", &sub_dup),
		 EXT2_ET_DIR_EXISTS, "duplicate mkdir rejected");
	CHECK(ext2fs_free_blocks_count(fs->super) == free_before,
	      "failed duplicate mkdir rolled back allocated block");

	/* ext2fs_expand_dir error paths and multi-block expansion */
	fs->flags &= ~EXT2_FLAG_RW;
	CHECK_RC(ext2fs_expand_dir(fs, sub1), EXT2_ET_RO_FILSYS,
		 "expand_dir on RO fs");
	fs->flags |= EXT2_FLAG_RW;

	saved_bmap = fs->block_map;
	fs->block_map = NULL;
	CHECK_RC(ext2fs_expand_dir(fs, sub1), EXT2_ET_NO_BLOCK_BITMAP,
		 "expand_dir without block_map");
	fs->block_map = saved_bmap;

	reg_ino = alloc_reg_inode(fs);
	CHECK(reg_ino != 0, "alloc reg inode");
	CHECK_RC(ext2fs_expand_dir(fs, reg_ino), EXT2_ET_NO_DIRECTORY,
		 "expand_dir on regular file rejected");

	CHECK_RC(ext2fs_expand_dir(fs, sub1), 0, "expand_dir 1 -> 2 blocks");
	CHECK_RC(ext2fs_expand_dir(fs, sub1), 0, "expand_dir 2 -> 3 blocks");
	CHECK_RC(ext2fs_read_inode(fs, sub1, &inode), 0, "read expanded sub1");
	CHECK(EXT2_I_SIZE(&inode) == 3072, "expanded dir i_size == 3072");

	teardown_fs(&fs);

	/* Inline directory creation via ext2fs_mkdir2 */
	fs = setup_fs(1024, 512, 128, 256,
		      EXT2_FEATURE_COMPAT_EXT_ATTR,
		      EXT4_FEATURE_INCOMPAT_INLINE_DATA |
		      EXT3_FEATURE_INCOMPAT_EXTENTS |
		      EXT2_FEATURE_INCOMPAT_FILETYPE,
		      EXT4_FEATURE_RO_COMPAT_METADATA_CSUM);
	CHECK_RC(ext2fs_mkdir2(fs, EXT2_ROOT_INO, 0, 0, 0, "inldir", &inl_sub),
		 0, "mkdir2 inline dir");
	CHECK_RC(ext2fs_read_inode(fs, inl_sub, &inode), 0, "read inldir");
	CHECK((inode.i_flags & EXT4_INLINE_DATA_FL) != 0,
	      "new dir has INLINE_DATA_FL");
	CHECK(inode.i_size == EXT4_MIN_INLINE_DATA_SIZE,
	      "inline dir i_size == 60");
	teardown_fs(&fs);

	printf("  test_mkdir_and_expanddir: ok\n");
}

/*
 * ext2fs_mkdir2() must fail cleanly if the system.data xattr of a new
 * inline data directory can't be created, as is always the case on a
 * file system with 128 byte inodes.
 */
static void test_mkdir_inline_data_init_failure(void)
{
	ext2_filsys		fs;
	ext2_ino_t		ino = 0, scratch_ino;
	struct ext2_inode	root_inode;
	__u16			root_links;
	__u32			free_inodes;

	fs = setup_fs(1024, 512, 128, EXT2_GOOD_OLD_INODE_SIZE,
		      EXT2_FEATURE_COMPAT_EXT_ATTR,
		      EXT4_FEATURE_INCOMPAT_INLINE_DATA |
		      EXT2_FEATURE_INCOMPAT_FILETYPE, 0);
	CHECK_RC(ext2fs_read_inode(fs, EXT2_ROOT_INO, &root_inode), 0,
		 "read root inode");
	root_links = root_inode.i_links_count;
	free_inodes = fs->super->s_free_inodes_count;

	CHECK_RC(ext2fs_mkdir2(fs, EXT2_ROOT_INO, 0, 0, 0, "dir", &ino),
		 EXT2_ET_EA_NO_SPACE, "mkdir2 without room for system.data");
	CHECK_RC(ext2fs_lookup(fs, EXT2_ROOT_INO, "dir", 3, NULL,
			       &scratch_ino), EXT2_ET_FILE_NOT_FOUND,
		 "failed mkdir2 did not link the new directory");
	CHECK_RC(ext2fs_read_inode(fs, EXT2_ROOT_INO, &root_inode), 0,
		 "reread root inode");
	CHECK(root_inode.i_links_count == root_links,
	      "failed mkdir2 left parent links_count alone");
	CHECK(fs->super->s_free_inodes_count == free_inodes,
	      "failed mkdir2 left free inodes count alone");
	CHECK(ino && !ext2fs_test_inode_bitmap2(fs->inode_map, ino),
	      "failed mkdir2 left the new inode unallocated");
	teardown_fs(&fs);
	printf("  test_mkdir_inline_data_init_failure: ok\n");
}

/*
 * Suite 3: ext2fs_link, ext2fs_unlink, ext2fs_lookup, and
 *          ext2fs_dir_iterate / ext2fs_dir_iterate2.
 */
struct dir_walk_info {
	int	dot_seen;
	int	dotdot_seen;
	int	csum_seen;
	int	deleted_seen;
	int	empty_seen;
	int	other_seen;
	int	abort_at;
	int	total;
	const char *mutate_name;
	ext2_ino_t new_ino;
};

static int dir_walk_cb(ext2_ino_t dir EXT2FS_ATTR((unused)),
		       int entry,
		       struct ext2_dir_entry *dirent,
		       int offset EXT2FS_ATTR((unused)),
		       int blocksize EXT2FS_ATTR((unused)),
		       char *buf EXT2FS_ATTR((unused)),
		       void *priv_data)
{
	struct dir_walk_info *wi = (struct dir_walk_info *) priv_data;
	int nlen = ext2fs_dirent_name_len(dirent);

	wi->total++;
	if (entry == DIRENT_DOT_FILE)
		wi->dot_seen++;
	else if (entry == DIRENT_DOT_DOT_FILE)
		wi->dotdot_seen++;
	else if (entry == DIRENT_CHECKSUM)
		wi->csum_seen++;
	else if (entry == DIRENT_DELETED_FILE)
		wi->deleted_seen++;
	else if (dirent->inode == 0)
		wi->empty_seen++;
	else
		wi->other_seen++;

	if (wi->mutate_name && dirent->inode != 0 &&
	    nlen == (int) strlen(wi->mutate_name) &&
	    strncmp(dirent->name, wi->mutate_name, nlen) == 0) {
		dirent->inode = wi->new_ino;
		return DIRENT_CHANGED;
	}
	if (wi->abort_at && wi->total >= wi->abort_at)
		return DIRENT_ABORT;
	return 0;
}

static void test_link_unlink_and_iterate(void)
{
	ext2_filsys		fs;
	ext2_ino_t		dir = 0, f1, f2, f3, f4, found = 0;
	struct dir_walk_info	wi;
	struct ext2_inode	inode;
	char			name[32], *blkbuf = NULL;
	blk64_t			blk0 = 0, blk1 = 0;
	int			i, filled = 0;
	errcode_t		rc;

	fs = setup_fs(1024, 1024, 256, 256,
		      EXT2_FEATURE_COMPAT_EXT_ATTR,
		      EXT3_FEATURE_INCOMPAT_EXTENTS |
		      EXT2_FEATURE_INCOMPAT_FILETYPE,
		      EXT4_FEATURE_RO_COMPAT_METADATA_CSUM);

	CHECK_RC(ext2fs_mkdir2(fs, EXT2_ROOT_INO, 0, 0, 0, "work", &dir), 0,
		 "mkdir work");
	f1 = alloc_reg_inode(fs);
	f2 = alloc_reg_inode(fs);
	f3 = alloc_reg_inode(fs);
	f4 = alloc_reg_inode(fs);

	/* RO and invalid-argument checks */
	fs->flags &= ~EXT2_FLAG_RW;
	CHECK_RC(ext2fs_link(fs, dir, "ro", f1, EXT2_FT_REG_FILE),
		 EXT2_ET_RO_FILSYS, "link on RO fs");
	CHECK_RC(ext2fs_unlink(fs, dir, "ro", f1, 0),
		 EXT2_ET_RO_FILSYS, "unlink on RO fs");
	fs->flags |= EXT2_FLAG_RW;
	CHECK_RC(ext2fs_unlink(fs, dir, NULL, 0, 0),
		 EXT2_ET_INVALID_ARGUMENT, "unlink with !name && !ino");

	/* Fill block 0 without EXT2FS_LINK_EXPAND until DIR_NO_SPACE */
	for (i = 0; i < 100; i++) {
		snprintf(name, sizeof(name), "item_%03d", i);
		rc = ext2fs_link(fs, dir, name, f1, EXT2_FT_REG_FILE);
		if (rc == EXT2_ET_DIR_NO_SPACE)
			break;
		CHECK_RC(rc, 0, "link item in block 0");
		filled++;
	}
	CHECK(filled > 20 && filled < 100, "block 0 filled cleanly");

	/* EXT2FS_LINK_EXPAND grows directory to 2 blocks automatically */
	CHECK_RC(ext2fs_link(fs, dir, "expanded_first", f2,
			     EXT2_FT_REG_FILE | EXT2FS_LINK_EXPAND), 0,
		 "link with EXT2FS_LINK_EXPAND");
	/* EXT2FS_LINK_APPEND places entry directly in last block */
	CHECK_RC(ext2fs_link(fs, dir, "appended_second", f3,
			     EXT2_FT_REG_FILE | EXT2FS_LINK_APPEND), 0,
		 "link with EXT2FS_LINK_APPEND");

	CHECK_RC(ext2fs_lookup(fs, dir, "expanded_first", 14, NULL, &found), 0,
		 "lookup expanded_first");
	CHECK(found == f2, "expanded_first -> f2");
	CHECK_RC(ext2fs_lookup(fs, dir, "appended_second", 15, NULL, &found), 0,
		 "lookup appended_second");
	CHECK(found == f3, "appended_second -> f3");

	/* Unlink middle entry in block 0 and verify DIRENT_FLAG_INCLUDE_REMOVED */
	CHECK_RC(ext2fs_unlink(fs, dir, "item_005", f1, 0), 0,
		 "unlink item_005");
	CHECK_RC(ext2fs_lookup(fs, dir, "item_005", 8, NULL, &found),
		 EXT2_ET_FILE_NOT_FOUND, "item_005 gone from lookup");

	memset(&wi, 0, sizeof(wi));
	CHECK_RC(ext2fs_dir_iterate2(fs, dir,
				     DIRENT_FLAG_INCLUDE_REMOVED |
				     DIRENT_FLAG_INCLUDE_CSUM,
				     NULL, dir_walk_cb, &wi), 0,
		 "dir_iterate2 with INCLUDE_REMOVED | INCLUDE_CSUM");
	CHECK(wi.dot_seen == 1 && wi.dotdot_seen == 1, "saw . and ..");
	CHECK(wi.csum_seen == 2, "saw 2 block checksum tails");
	CHECK(wi.deleted_seen >= 1, "saw deleted item_005 entry");

	/* Unlink with mismatched ino fails without FORCE, succeeds with FORCE */
	CHECK_RC(ext2fs_unlink(fs, dir, "appended_second", f1, 0),
		 EXT2_ET_DIR_NO_SPACE, "unlink mismatched ino rejected");
	CHECK_RC(ext2fs_unlink(fs, dir, "appended_second", f1,
			       EXT2FS_UNLINK_FORCE), 0,
		 "unlink with EXT2FS_UNLINK_FORCE");
	CHECK_RC(ext2fs_lookup(fs, dir, "appended_second", 15, NULL, &found),
		 EXT2_ET_FILE_NOT_FOUND, "appended_second unlinked");

	/* Unlink first entry of block 1 (offset == 0 -> dirent->inode = 0) */
	CHECK_RC(ext2fs_unlink(fs, dir, NULL, f2, 0), 0,
		 "unlink by inode number only (offset 0 in block 1)");
	memset(&wi, 0, sizeof(wi));
	CHECK_RC(ext2fs_dir_iterate2(fs, dir, DIRENT_FLAG_INCLUDE_EMPTY,
				     NULL, dir_walk_cb, &wi), 0,
		 "dir_iterate2 with INCLUDE_EMPTY");
	CHECK(wi.empty_seen >= 1, "offset-0 unlinked slot seen as empty");

	/* Reuse empty slot & test DIRENT_CHANGED writeback + DIRENT_ABORT */
	CHECK_RC(ext2fs_link(fs, dir, "reused_slot", f2, EXT2_FT_REG_FILE), 0,
		 "reuse empty slot via ext2fs_link");
	memset(&wi, 0, sizeof(wi));
	wi.mutate_name = "reused_slot";
	wi.new_ino = f4;
	CHECK_RC(ext2fs_dir_iterate2(fs, dir, 0, NULL, dir_walk_cb, &wi), 0,
		 "DIRENT_CHANGED writeback");
	CHECK_RC(ext2fs_lookup(fs, dir, "reused_slot", 11, NULL, &found), 0,
		 "lookup after DIRENT_CHANGED");
	CHECK(found == f4, "DIRENT_CHANGED persisted new inode & csum");

	memset(&wi, 0, sizeof(wi));
	wi.abort_at = 3;
	CHECK_RC(ext2fs_dir_iterate2(fs, dir, 0, NULL, dir_walk_cb, &wi), 0,
		 "DIRENT_ABORT early termination");
	CHECK(wi.total == 3, "DIRENT_ABORT stopped after 3 entries");

	/* Corrupt rec_len in block 1 returns EXT2_ET_DIR_CORRUPTED */
	CHECK_RC(ext2fs_read_inode(fs, dir, &inode), 0, "read dir inode");
	CHECK_RC(ext2fs_bmap2(fs, dir, &inode, NULL, 0, 0, NULL, &blk0), 0,
		 "bmap blk0");
	CHECK_RC(ext2fs_bmap2(fs, dir, &inode, NULL, 0, 1, NULL, &blk1), 0,
		 "bmap blk1");
	CHECK_RC(ext2fs_get_mem(fs->blocksize, &blkbuf), 0, "alloc blkbuf");
	CHECK_RC(io_channel_read_blk64(fs->io, blk1, 1, blkbuf), 0,
		 "read blk1 raw");
	/* < 8 and % 4 != 0; the block is raw, so use on-disk byte order */
	((struct ext2_dir_entry *) blkbuf)->rec_len = ext2fs_cpu_to_le16(6);
	fs->flags |= EXT2_FLAG_IGNORE_CSUM_ERRORS;
	CHECK_RC(io_channel_write_blk64(fs->io, blk1, 1, blkbuf), 0,
		 "write corrupt rec_len blk1");
	memset(&wi, 0, sizeof(wi));
	CHECK_RC(ext2fs_dir_iterate2(fs, dir, 0, NULL, dir_walk_cb, &wi),
		 EXT2_ET_DIR_CORRUPTED, "corrupt rec_len detected");
	ext2fs_free_mem(&blkbuf);

	teardown_fs(&fs);
	printf("  test_link_unlink_and_iterate: ok\n");
}

/*
 * Suite 4: HTree (EXT2_INDEX_FL) indexed directory leaf splitting and
 *          multi-level tree depth growth via ext2fs_link().
 */
static void test_htree_dx_link(void)
{
	ext2_filsys			fs;
	ext2_ino_t			hdir = 0, target_ino, found = 0;
	struct ext2_inode		inode;
	struct ext2_dir_entry		*de;
	struct ext2_dx_root_info	*root;
	struct ext2_dx_countlimit	*cl;
	struct ext2_dx_entry		*ent;
	blk64_t				b0 = 0, b1 = 0;
	char				*rbuf = NULL, *lbuf = NULL;
	char				name[32];
	int				i;

	fs = setup_fs(1024, 2048, 256, 256,
		      EXT2_FEATURE_COMPAT_DIR_INDEX |
		      EXT2_FEATURE_COMPAT_EXT_ATTR,
		      EXT3_FEATURE_INCOMPAT_EXTENTS |
		      EXT2_FEATURE_INCOMPAT_FILETYPE,
		      EXT4_FEATURE_RO_COMPAT_METADATA_CSUM);
	fs->super->s_def_hash_version = EXT2_HASH_HALF_MD4;

	CHECK_RC(ext2fs_mkdir2(fs, EXT2_ROOT_INO, 0, 0, 0, "htree", &hdir), 0,
		 "mkdir htree");
	CHECK_RC(ext2fs_expand_dir(fs, hdir), 0, "expand htree to 2 blocks");
	CHECK_RC(ext2fs_read_inode(fs, hdir, &inode), 0, "read hdir inode");
	CHECK_RC(ext2fs_bmap2(fs, hdir, &inode, NULL, 0, 0, NULL, &b0), 0,
		 "bmap hdir lblk 0");
	CHECK_RC(ext2fs_bmap2(fs, hdir, &inode, NULL, 0, 1, NULL, &b1), 0,
		 "bmap hdir lblk 1");

	/*
	 * Format lblk 0 as a valid DX root block with limit = 4 entries so
	 * inserting ~220 entries splits leaves AND grows indirect_levels
	 * from 0 -> 1!
	 */
	CHECK_RC(ext2fs_get_memzero(fs->blocksize, &rbuf), 0, "alloc rbuf");
	de = (struct ext2_dir_entry *) rbuf;
	de->inode = hdir;
	ext2fs_dirent_set_name_len(de, 1);
	ext2fs_dirent_set_file_type(de, EXT2_FT_DIR);
	de->rec_len = 12;
	de->name[0] = '.';

	de = (struct ext2_dir_entry *) (rbuf + 12);
	de->inode = EXT2_ROOT_INO;
	ext2fs_dirent_set_name_len(de, 2);
	ext2fs_dirent_set_file_type(de, EXT2_FT_DIR);
	de->rec_len = fs->blocksize - 12;
	de->name[0] = '.';
	de->name[1] = '.';

	root = (struct ext2_dx_root_info *) (rbuf + 24);
	root->hash_version = EXT2_HASH_HALF_MD4;
	root->info_length = sizeof(struct ext2_dx_root_info);
	root->indirect_levels = 0;

	cl = (struct ext2_dx_countlimit *) (rbuf + 32);
	cl->limit = ext2fs_cpu_to_le16(4);
	cl->count = ext2fs_cpu_to_le16(1);
	ent = (struct ext2_dx_entry *) cl;
	ent[0].block = ext2fs_cpu_to_le32(1);

	CHECK_RC(ext2fs_write_dir_block4(fs, b0, rbuf, 0, hdir), 0,
		 "write dx root block");
	CHECK_RC(ext2fs_new_dir_block(fs, 0, 0, &lbuf), 0,
		 "new empty leaf block");
	CHECK_RC(ext2fs_write_dir_block4(fs, b1, lbuf, 0, hdir), 0,
		 "write initial leaf block");

	inode.i_flags |= EXT2_INDEX_FL;
	CHECK_RC(ext2fs_write_inode(fs, hdir, &inode), 0,
		 "set EXT2_INDEX_FL on hdir");

	target_ino = alloc_reg_inode(fs);
	for (i = 0; i < 220; i++) {
		snprintf(name, sizeof(name), "htree_file_%04d", i);
		CHECK_RC(ext2fs_link(fs, hdir, name, target_ino,
				     EXT2_FT_REG_FILE), 0,
			 "dx_link entry");
	}

	/* Verify tree grew to indirect_levels == 1 and every entry resolves */
	CHECK_RC(ext2fs_read_dir_block4(fs, b0, rbuf, 0, hdir), 0,
		 "re-read dx root with valid csum");
	root = (struct ext2_dx_root_info *) (rbuf + 24);
	CHECK(root->indirect_levels == 1,
	      "HTree grew from 0 to 1 indirect level");

	for (i = 0; i < 220; i += 17) {
		snprintf(name, sizeof(name), "htree_file_%04d", i);
		found = 0;
		CHECK_RC(ext2fs_lookup(fs, hdir, name, strlen(name),
				       NULL, &found), 0,
			 "lookup HTree entry");
		CHECK(found == target_ino, "HTree lookup matched target_ino");
	}

	ext2fs_free_mem(&lbuf);
	ext2fs_free_mem(&rbuf);
	teardown_fs(&fs);
	printf("  test_htree_dx_link: ok\n");
}

/*
 * Helpers for the ext2fs_link() free space and leaf split tests below.
 */
static void put_dirent(ext2_filsys fs, char *buf, unsigned int offset,
		       ext2_ino_t ino, const char *name, unsigned int rec_len)
{
	struct ext2_dir_entry	*de = (struct ext2_dir_entry *) (buf + offset);
	int			len = name ? strlen(name) : 0;

	de->inode = ino;
	ext2fs_set_rec_len(fs, rec_len, de);
	ext2fs_dirent_set_name_len(de, len);
	ext2fs_dirent_set_file_type(de, ino ? EXT2_FT_REG_FILE : 0);
	if (len)
		memcpy(de->name, name, len);
}

struct name_count {
	const char	*name;
	int		count;
};

static int count_name_cb(ext2_ino_t dir EXT2FS_ATTR((unused)),
			 int entry EXT2FS_ATTR((unused)),
			 struct ext2_dir_entry *dirent,
			 int offset EXT2FS_ATTR((unused)),
			 int blocksize EXT2FS_ATTR((unused)),
			 char *buf EXT2FS_ATTR((unused)),
			 void *priv_data)
{
	struct name_count	*nc = (struct name_count *) priv_data;
	int			len = ext2fs_dirent_name_len(dirent);

	if (len == (int) strlen(nc->name) &&
	    strncmp(dirent->name, nc->name, len) == 0)
		nc->count++;
	return 0;
}

/* Number of times name occurs in dir, or -1 if dir can't be iterated */
static int count_name(ext2_filsys fs, ext2_ino_t dir, const char *name)
{
	struct name_count	nc;

	nc.name = name;
	nc.count = 0;
	if (ext2fs_dir_iterate2(fs, dir, 0, NULL, count_name_cb, &nc))
		return -1;
	return nc.count;
}

/*
 * Create an HTree directory whose root has room for only 4 index
 * entries and points at a single leaf (logical block 1) holding the
 * entries in leaf; the leaf's checksum tail is set up here.
 */
static ext2_ino_t make_htree_dir(ext2_filsys fs, const char *name, char *leaf)
{
	ext2_ino_t			dir = 0;
	struct ext2_inode		inode;
	struct ext2_dir_entry		*de;
	struct ext2_dx_root_info	*root;
	struct ext2_dx_countlimit	*cl;
	struct ext2_dx_entry		*ent;
	blk64_t				b0 = 0, b1 = 0;
	char				*rbuf = NULL;

	CHECK_RC(ext2fs_mkdir2(fs, EXT2_ROOT_INO, 0, 0, 0, name, &dir), 0,
		 "mkdir htree dir");
	CHECK_RC(ext2fs_expand_dir(fs, dir), 0, "expand htree dir");
	CHECK_RC(ext2fs_read_inode(fs, dir, &inode), 0, "read htree dir");
	CHECK_RC(ext2fs_bmap2(fs, dir, &inode, NULL, 0, 0, NULL, &b0), 0,
		 "bmap htree dir lblk 0");
	CHECK_RC(ext2fs_bmap2(fs, dir, &inode, NULL, 0, 1, NULL, &b1), 0,
		 "bmap htree dir lblk 1");

	CHECK_RC(ext2fs_get_memzero(fs->blocksize, &rbuf), 0, "alloc rbuf");
	de = (struct ext2_dir_entry *) rbuf;
	de->inode = dir;
	ext2fs_dirent_set_name_len(de, 1);
	ext2fs_dirent_set_file_type(de, EXT2_FT_DIR);
	de->rec_len = 12;
	de->name[0] = '.';
	de = (struct ext2_dir_entry *) (rbuf + 12);
	de->inode = EXT2_ROOT_INO;
	ext2fs_dirent_set_name_len(de, 2);
	ext2fs_dirent_set_file_type(de, EXT2_FT_DIR);
	de->rec_len = fs->blocksize - 12;
	de->name[0] = '.';
	de->name[1] = '.';
	root = (struct ext2_dx_root_info *) (rbuf + 24);
	root->hash_version = EXT2_HASH_HALF_MD4;
	root->info_length = sizeof(struct ext2_dx_root_info);
	cl = (struct ext2_dx_countlimit *) (rbuf + 32);
	cl->limit = ext2fs_cpu_to_le16(4);
	cl->count = ext2fs_cpu_to_le16(1);
	ent = (struct ext2_dx_entry *) cl;
	ent[0].block = ext2fs_cpu_to_le32(1);
	CHECK_RC(ext2fs_write_dir_block4(fs, b0, rbuf, 0, dir), 0,
		 "write dx root block");
	ext2fs_free_mem(&rbuf);

	ext2fs_initialize_dirent_tail(fs,
				      EXT2_DIRENT_TAIL(leaf, fs->blocksize));
	CHECK_RC(ext2fs_write_dir_block4(fs, b1, leaf, 0, dir), 0,
		 "write htree leaf block");
	inode.i_flags |= EXT2_INDEX_FL;
	CHECK_RC(ext2fs_write_inode(fs, dir, &inode), 0,
		 "set EXT2_INDEX_FL");
	return dir;
}

/*
 * Entries cleared in place (e.g. by e2fsck) can leave a run of several
 * consecutive unused directory entries.  ext2fs_link() must merge the
 * whole run when looking for room for a new name, not just pairs of
 * entries, both in linear directories and in HTree leaves (where
 * failing to find room splits the leaf).
 */
static void test_link_merges_unused_entries(void)
{
	ext2_filsys		fs;
	ext2_ino_t		dir = 0, hdir, ino, found = 0;
	struct ext2_inode	inode;
	blk64_t			blk = 0;
	char			*buf = NULL;
	const char		*name;
	unsigned int		off;

	fs = setup_fs(1024, 1024, 256, 256,
		      EXT2_FEATURE_COMPAT_DIR_INDEX |
		      EXT2_FEATURE_COMPAT_EXT_ATTR,
		      EXT3_FEATURE_INCOMPAT_EXTENTS |
		      EXT2_FEATURE_INCOMPAT_FILETYPE,
		      EXT4_FEATURE_RO_COMPAT_METADATA_CSUM);
	ino = alloc_reg_inode(fs);
	CHECK_RC(ext2fs_get_memzero(fs->blocksize, &buf), 0, "alloc buf");
	/* 40 characters, so the new entry needs 48 bytes */
	name = "a_forty_character_name_for_the_new_entry";

	/*
	 * Linear directory: ".", "..", then 988 free bytes split into
	 * 81 12-byte and two 8-byte unused entries (ending right before
	 * the 12-byte checksum tail).  No two adjacent entries add up
	 * to 48 bytes.
	 */
	CHECK_RC(ext2fs_mkdir2(fs, EXT2_ROOT_INO, 0, 0, 0, "linear", &dir), 0,
		 "mkdir linear");
	CHECK_RC(ext2fs_read_inode(fs, dir, &inode), 0, "read linear");
	CHECK_RC(ext2fs_bmap2(fs, dir, &inode, NULL, 0, 0, NULL, &blk), 0,
		 "bmap linear lblk 0");
	CHECK_RC(ext2fs_read_dir_block4(fs, blk, buf, 0, dir), 0,
		 "read linear block");
	ext2fs_set_rec_len(fs, 12, (struct ext2_dir_entry *) (buf + 12));
	for (off = 24; off < 996; off += 12)
		put_dirent(fs, buf, off, 0, NULL, 12);
	put_dirent(fs, buf, 996, 0, NULL, 8);
	put_dirent(fs, buf, 1004, 0, NULL, 8);
	CHECK_RC(ext2fs_write_dir_block4(fs, blk, buf, 0, dir), 0,
		 "write fragmented linear block");

	CHECK_RC(ext2fs_link(fs, dir, name, ino, EXT2_FT_REG_FILE), 0,
		 "link into a run of unused entries");
	CHECK_RC(ext2fs_lookup(fs, dir, name, strlen(name), NULL, &found), 0,
		 "lookup name in linear dir");
	CHECK(found == ino, "linear dir name -> ino");
	CHECK_RC(ext2fs_read_dir_block4(fs, blk, buf, 0, dir), 0,
		 "read merged linear block");
	CHECK(((struct ext2_dir_entry *) (buf + 24))->rec_len == 988,
	      "trailing 8-byte unused entry merged up to csum tail");

	/*
	 * HTree leaf made up of 83 12-byte and one 16-byte unused
	 * entries: the new name fits without splitting the leaf.
	 */
	memset(buf, 0, fs->blocksize);
	for (off = 0; off < 996; off += 12)
		put_dirent(fs, buf, off, 0, NULL, 12);
	put_dirent(fs, buf, 996, 0, NULL, 16);
	hdir = make_htree_dir(fs, "htree", buf);

	CHECK_RC(ext2fs_link(fs, hdir, name, ino, EXT2_FT_REG_FILE), 0,
		 "link into a run of unused HTree leaf entries");
	CHECK_RC(ext2fs_read_inode(fs, hdir, &inode), 0, "read htree");
	CHECK(EXT2_I_SIZE(&inode) == 2 * fs->blocksize,
	      "HTree leaf was not split");
	CHECK_RC(ext2fs_lookup(fs, hdir, name, strlen(name), NULL, &found), 0,
		 "lookup name in HTree dir");
	CHECK(found == ino, "HTree dir name -> ino");

	/*
	 * An unused entry followed by a corrupt one (rec_len 0) must not
	 * make ext2fs_link() loop forever.  The block is written raw, so
	 * patch it in on-disk (little endian) byte order.
	 */
	CHECK_RC(io_channel_read_blk64(fs->io, blk, 1, buf), 0,
		 "re-read linear block");
	memset(buf + 24, 0, 20);
	((struct ext2_dir_entry *) (buf + 24))->rec_len =
		ext2fs_cpu_to_le16(12);
	fs->flags |= EXT2_FLAG_IGNORE_CSUM_ERRORS;
	CHECK_RC(io_channel_write_blk64(fs->io, blk, 1, buf), 0,
		 "write corrupt linear block");
	CHECK_RC(ext2fs_link(fs, dir, name, ino, EXT2_FT_REG_FILE),
		 EXT2_ET_DIR_CORRUPTED, "rec_len 0 after unused entry");
	fs->flags &= ~EXT2_FLAG_IGNORE_CSUM_ERRORS;

	ext2fs_free_mem(&buf);
	teardown_fs(&fs);
	printf("  test_link_merges_unused_entries: ok\n");
}

/*
 * Split of an HTree leaf whose entries all fit into half a block (the
 * leaf only overflowed because its free space was spread out), and of
 * a corrupt leaf with fewer than two named entries.
 */
static void test_htree_split_leaf_edge_cases(void)
{
	ext2_filsys		fs;
	ext2_ino_t		hdir, ino, found = 0;
	struct ext2_inode	inode;
	blk64_t			lblk1 = 0;
	ext2_dirhash_t		hx = 0, hy = 0;
	char			*buf = NULL, *tmp;
	char			*xname, *yname, zname[256];
	char			names[2][256];
	int			hash_alg = EXT2_HASH_HALF_MD4;
	unsigned int		off, xlen;

	fs = setup_fs(1024, 1024, 256, 256,
		      EXT2_FEATURE_COMPAT_DIR_INDEX |
		      EXT2_FEATURE_COMPAT_EXT_ATTR,
		      EXT3_FEATURE_INCOMPAT_EXTENTS |
		      EXT2_FEATURE_INCOMPAT_FILETYPE,
		      EXT4_FEATURE_RO_COMPAT_METADATA_CSUM);
	ino = alloc_reg_inode(fs);
	CHECK_RC(ext2fs_get_memzero(fs->blocksize, &buf), 0, "alloc buf");
	if (fs->super->s_flags & EXT2_FLAGS_UNSIGNED_HASH)
		hash_alg += 3;

	/*
	 * Pick a 200-character xname with a lower hash than the
	 * 255-character yname so yname (264 bytes) is copied into buf2
	 * first and xname (208 bytes) is repacked into leaf_pblk second.
	 */
	memset(names[1], 'y', 255);
	names[1][255] = '\0';
	yname = names[1];
	CHECK_RC(ext2fs_dirhash2(hash_alg, yname, 255, fs->encoding, 0,
				 fs->super->s_hash_seed, &hy, NULL), 0,
		 "hash yname");
	xname = names[0];
	for (off = 'a'; off <= 'x'; off++) {
		memset(xname, (int) off, 200);
		xname[200] = '\0';
		CHECK_RC(ext2fs_dirhash2(hash_alg, xname, 200, fs->encoding, 0,
					 fs->super->s_hash_seed, &hx, NULL), 0,
			 "hash xname");
		if (hx < hy)
			break;
	}
	if (hx >= hy) {
		memset(xname, 'x', 255);
		xname[255] = '\0';
		CHECK_RC(ext2fs_dirhash2(hash_alg, xname, 255, fs->encoding, 0,
					 fs->super->s_hash_seed, &hx, NULL), 0,
			 "hash fallback xname");
		if (hx > hy) {
			tmp = xname;
			xname = yname;
			yname = tmp;
		}
	}
	xlen = EXT2_DIR_REC_LEN(strlen(xname));
	memset(zname, 'z', 255);
	zname[255] = '\0';

	/*
	 * Leaf: 260 unused bytes, xname (xlen bytes used, 260 free),
	 * yname (264 used of remaining bytes).  The 264-byte entry for
	 * zname fits nowhere, and both named entries together fit into
	 * half a block.
	 */
	put_dirent(fs, buf, 0, 0, NULL, 260);
	put_dirent(fs, buf, 260, ino, xname, xlen + 260);
	put_dirent(fs, buf, 260 + xlen + 260, ino, yname,
		   fs->blocksize - 12 - (260 + xlen + 260));
	hdir = make_htree_dir(fs, "split", buf);

	CHECK_RC(ext2fs_link(fs, hdir, zname, ino, EXT2_FT_REG_FILE), 0,
		 "link zname, splitting the leaf");
	CHECK(count_name(fs, hdir, xname) == 1, "xname present once");
	CHECK(count_name(fs, hdir, yname) == 1, "yname present once");
	CHECK(count_name(fs, hdir, zname) == 1, "zname present once");
	CHECK_RC(ext2fs_lookup(fs, hdir, zname, 255, NULL, &found), 0,
		 "lookup zname");
	CHECK(found == ino, "zname -> ino");
	CHECK_RC(ext2fs_read_inode(fs, hdir, &inode), 0, "read split hdir");
	CHECK_RC(ext2fs_bmap2(fs, hdir, &inode, NULL, 0, 1, NULL, &lblk1), 0,
		 "bmap split hdir lblk 1");
	CHECK_RC(ext2fs_read_dir_block4(fs, lblk1, buf, 0, hdir), 0,
		 "read repacked old leaf");
	CHECK(memchr(buf + xlen, 'y', fs->blocksize - 12 - xlen) == NULL,
	      "repacked old leaf slack space does not leak moved yname");

	/*
	 * Corrupt leaf: one named entry, the rest in-use entries with
	 * empty names.  Splitting it is impossible; ext2fs_link() must
	 * report the corruption.
	 */
	memset(buf, 0, fs->blocksize);
	put_dirent(fs, buf, 0, ino, "a", 12);
	for (off = 12; off < 996; off += 12)
		put_dirent(fs, buf, off, ino, NULL, 12);
	put_dirent(fs, buf, 996, ino, NULL, 16);
	hdir = make_htree_dir(fs, "corrupt", buf);

	CHECK_RC(ext2fs_link(fs, hdir, "bb", ino, EXT2_FT_REG_FILE),
		 EXT2_ET_DIR_CORRUPTED, "split of leaf with < 2 names");

	ext2fs_free_mem(&buf);
	teardown_fs(&fs);
	printf("  test_htree_split_leaf_edge_cases: ok\n");
}

/*
 * An HTree leaf whose entries stop short of the end of the block: the
 * remaining bytes are too few to hold an entry header, so the split
 * must report corruption instead of reading a header past the end of
 * the block buffer.
 */
static void test_htree_split_leaf_short_tail(void)
{
	ext2_filsys		fs;
	ext2_ino_t		hdir, ino;
	char			*buf = NULL;
	char			names[4][256], zname[256];
	unsigned int		i, off;

	fs = setup_fs(1024, 1024, 256, 256,
		      EXT2_FEATURE_COMPAT_DIR_INDEX |
		      EXT2_FEATURE_COMPAT_EXT_ATTR,
		      EXT3_FEATURE_INCOMPAT_EXTENTS |
		      EXT2_FEATURE_INCOMPAT_FILETYPE, 0);
	ino = alloc_reg_inode(fs);
	CHECK_RC(ext2fs_get_memzero(fs->blocksize, &buf), 0, "alloc buf");

	/*
	 * Three 255-character names (264 bytes each) and one
	 * 220-character name (228 bytes) leave no free space and end at
	 * offset 1020, four bytes short of the end of the block.
	 */
	off = 0;
	for (i = 0; i < 3; i++) {
		memset(names[i], 'a' + (int) i, 255);
		names[i][255] = 0;
		put_dirent(fs, buf, off, ino, names[i], 264);
		off += 264;
	}
	memset(names[3], 'd', 220);
	names[3][220] = 0;
	put_dirent(fs, buf, off, ino, names[3], 228);
	hdir = make_htree_dir(fs, "shorttail", buf);

	memset(zname, 'z', 255);
	zname[255] = 0;
	CHECK_RC(ext2fs_link(fs, hdir, zname, ino, EXT2_FT_REG_FILE),
		 EXT2_ET_DIR_CORRUPTED,
		 "split of a leaf whose entries stop short of the block end");

	ext2fs_free_mem(&buf);
	teardown_fs(&fs);
	printf("  test_htree_split_leaf_short_tail: ok\n");
}

/*
 * EXT2FS_LINK_APPEND makes ext2fs_link() try the directory's last
 * block first.  If the directory's size or block map doesn't lead to
 * such a block, it must fall back to searching the whole directory.
 */
static void test_link_append_fallback(void)
{
	ext2_filsys		fs;
	ext2_ino_t		dir = 0, ino, found = 0;
	struct ext2_inode	inode;
	blk64_t			uninit_blk = 0;
	char			*bait = NULL, *before = NULL, *after = NULL;

	fs = setup_fs(1024, 1024, 256, 256,
		      EXT2_FEATURE_COMPAT_EXT_ATTR,
		      EXT3_FEATURE_INCOMPAT_EXTENTS |
		      EXT2_FEATURE_INCOMPAT_FILETYPE,
		      EXT4_FEATURE_RO_COMPAT_METADATA_CSUM);
	ino = alloc_reg_inode(fs);

	/* i_size smaller than a block: there is no last block */
	CHECK_RC(ext2fs_mkdir2(fs, EXT2_ROOT_INO, 0, 0, 0, "small", &dir), 0,
		 "mkdir small");
	CHECK_RC(ext2fs_read_inode(fs, dir, &inode), 0, "read small");
	inode.i_size = 0;
	CHECK_RC(ext2fs_write_inode(fs, dir, &inode), 0, "set i_size to 0");
	CHECK_RC(ext2fs_link(fs, dir, "f1", ino,
			     EXT2_FT_REG_FILE | EXT2FS_LINK_APPEND), 0,
		 "append to directory with i_size 0");
	CHECK_RC(ext2fs_lookup(fs, dir, "f1", 2, NULL, &found), 0,
		 "lookup f1");
	CHECK(found == ino, "f1 -> ino");

	/*
	 * The last block is a hole.  Physical block 0 contains an empty
	 * directory block, which must not be mistaken for it.
	 */
	CHECK_RC(ext2fs_mkdir2(fs, EXT2_ROOT_INO, 0, 0, 0, "sparse", &dir), 0,
		 "mkdir sparse");
	CHECK_RC(ext2fs_expand_dir(fs, dir), 0, "expand sparse");
	CHECK_RC(ext2fs_read_inode(fs, dir, &inode), 0, "read sparse");
	CHECK_RC(ext2fs_punch(fs, dir, &inode, NULL, 1, ~0ULL), 0,
		 "punch out last block of sparse");
	CHECK(EXT2_I_SIZE(&inode) == 2 * fs->blocksize,
	      "sparse still has two blocks' worth of i_size");
	CHECK_RC(ext2fs_new_dir_block(fs, 0, 0, &bait), 0, "new bait block");
	CHECK_RC(ext2fs_write_dir_block4(fs, 0, bait, 0, dir), 0,
		 "write bait to block 0");
	CHECK_RC(ext2fs_get_mem(fs->blocksize, &before), 0, "alloc before");
	CHECK_RC(ext2fs_get_mem(fs->blocksize, &after), 0, "alloc after");
	CHECK_RC(io_channel_read_blk64(fs->io, 0, 1, before), 0,
		 "read block 0");

	CHECK_RC(ext2fs_link(fs, dir, "f2", ino,
			     EXT2_FT_REG_FILE | EXT2FS_LINK_APPEND), 0,
		 "append to directory ending in a hole");
	CHECK_RC(ext2fs_lookup(fs, dir, "f2", 2, NULL, &found), 0,
		 "lookup f2");
	CHECK(found == ino, "f2 -> ino");
	CHECK_RC(io_channel_read_blk64(fs->io, 0, 1, after), 0,
		 "re-read block 0");
	CHECK(memcmp(before, after, fs->blocksize) == 0,
	      "block 0 left alone");

	/* Corrupt i_size_high causing EXT2_ET_FILE_TOO_BIG falls back */
	CHECK_RC(ext2fs_read_inode(fs, dir, &inode), 0, "re-read sparse");
	inode.i_size_high = 0x1000;
	CHECK_RC(ext2fs_write_inode(fs, dir, &inode), 0,
		 "set corrupt i_size_high");
	CHECK_RC(ext2fs_link(fs, dir, "f3", ino,
			     EXT2_FT_REG_FILE | EXT2FS_LINK_APPEND), 0,
		 "append to directory with corrupt i_size_high");
	CHECK_RC(ext2fs_lookup(fs, dir, "f3", 2, NULL, &found), 0,
		 "lookup f3");
	CHECK(found == ino, "f3 -> ino");

	/* Last block mapped by an uninitialized extent is also skipped */
	CHECK_RC(ext2fs_read_inode(fs, dir, &inode), 0, "read dir for uninit");
	inode.i_size_high = 0;
	inode.i_size = 2 * fs->blocksize;
	CHECK_RC(ext2fs_alloc_block2(fs, 0, NULL, &uninit_blk), 0,
		 "alloc uninit_blk");
	CHECK_RC(ext2fs_write_dir_block4(fs, uninit_blk, bait, 0, dir), 0,
		 "write bait to uninit_blk");
	CHECK_RC(io_channel_read_blk64(fs->io, uninit_blk, 1, before), 0,
		 "read uninit_blk before");
	CHECK_RC(ext2fs_bmap2(fs, dir, &inode, NULL, BMAP_SET | BMAP_UNINIT, 1,
			      NULL, &uninit_blk), 0,
		 "map lblk 1 as UNINIT");
	CHECK_RC(ext2fs_write_inode(fs, dir, &inode), 0,
		 "write dir with UNINIT lblk 1");
	CHECK_RC(ext2fs_link(fs, dir, "f4", ino,
			     EXT2_FT_REG_FILE | EXT2FS_LINK_APPEND), 0,
		 "append to directory ending in UNINIT extent");
	CHECK_RC(ext2fs_lookup(fs, dir, "f4", 2, NULL, &found), 0,
		 "lookup f4");
	CHECK(found == ino, "f4 -> ino");
	CHECK_RC(io_channel_read_blk64(fs->io, uninit_blk, 1, after), 0,
		 "re-read uninit_blk");
	CHECK(memcmp(before, after, fs->blocksize) == 0,
	      "uninit_blk left alone");

	ext2fs_free_mem(&after);
	ext2fs_free_mem(&before);
	ext2fs_free_mem(&bait);
	teardown_fs(&fs);
	printf("  test_link_append_fallback: ok\n");
}

/*
 * On a 64KiB-block filesystem, a directory entry spanning a whole block
 * has a rec_len of 65536, which is stored on disk as 0xFFFF
 * (EXT4_MAX_REC_LEN).  ext2fs_unlink() must use that encoding when it
 * merges the removed entry into the one before it.
 */
static void test_unlink_64k_block(void)
{
	ext2_filsys		fs;
	ext2_ino_t		dir = 0, ino, found = 0;
	struct ext2_inode	inode;
	struct ext2_dir_entry	*de;
	blk64_t			blk = 0;
	unsigned int		rec_len = 0;
	char			*buf = NULL;

	fs = setup_fs(65536, 64, 256, 256, 0,
		      EXT2_FEATURE_INCOMPAT_FILETYPE, 0);
	ino = alloc_reg_inode(fs);
	CHECK_RC(ext2fs_mkdir2(fs, EXT2_ROOT_INO, 0, 0, 0, "big", &dir), 0,
		 "mkdir big");
	CHECK_RC(ext2fs_expand_dir(fs, dir), 0, "expand big");

	/* Logical block 1 now holds "first" and "second", in that order */
	CHECK_RC(ext2fs_link(fs, dir, "first", ino,
			     EXT2_FT_REG_FILE | EXT2FS_LINK_APPEND), 0,
		 "append first");
	CHECK_RC(ext2fs_link(fs, dir, "second", ino,
			     EXT2_FT_REG_FILE | EXT2FS_LINK_APPEND), 0,
		 "append second");
	CHECK_RC(ext2fs_unlink(fs, dir, "second", ino, 0), 0,
		 "unlink second");

	CHECK_RC(ext2fs_read_inode(fs, dir, &inode), 0, "read big");
	CHECK_RC(ext2fs_bmap2(fs, dir, &inode, NULL, 0, 1, NULL, &blk), 0,
		 "bmap big lblk 1");
	CHECK_RC(ext2fs_get_mem(fs->blocksize, &buf), 0, "alloc buf");
	CHECK_RC(ext2fs_read_dir_block4(fs, blk, buf, 0, dir), 0,
		 "read big lblk 1");
	de = (struct ext2_dir_entry *) buf;
	CHECK(ext2fs_dirent_name_len(de) == 5 &&
	      strncmp(de->name, "first", 5) == 0, "first entry is first");
	CHECK(de->rec_len == 0xFFFF, "rec_len 65536 stored as 0xFFFF");
	CHECK_RC(ext2fs_get_rec_len(fs, de, &rec_len), 0, "get rec_len");
	CHECK(rec_len == 65536, "first entry spans the block");
	CHECK_RC(ext2fs_lookup(fs, dir, "first", 5, NULL, &found), 0,
		 "lookup first");
	CHECK_RC(ext2fs_lookup(fs, dir, "second", 6, NULL, &found),
		 EXT2_ET_FILE_NOT_FOUND, "second is gone");

	ext2fs_free_mem(&buf);
	teardown_fs(&fs);
	printf("  test_unlink_64k_block: ok\n");
}

/*
 * Suite 5: ext2fs_symlink, ext2fs_is_fast_symlink, ext2fs_namei,
 *          ext2fs_namei_follow, ext2fs_follow_link, and ext2fs_get_pathname.
 */
static void test_symlinks_namei_and_pathname(void)
{
	ext2_filsys		fs;
	ext2_ino_t		dir_a = 0, dir_b = 0, file_ino, orphan_dir = 0;
	ext2_ino_t		sym_ino = 0, resolved = 0;
	struct ext2_inode	inode;
	char			long_target[1100], med_target[96], big_target[240];
	char			*path = NULL;

	/* First test fast + slow block symlinks on a non-inline filesystem */
	fs = setup_fs(1024, 1024, 256, 256,
		      EXT2_FEATURE_COMPAT_EXT_ATTR,
		      EXT3_FEATURE_INCOMPAT_EXTENTS |
		      EXT2_FEATURE_INCOMPAT_FILETYPE,
		      EXT4_FEATURE_RO_COMPAT_METADATA_CSUM);

	CHECK_RC(ext2fs_mkdir2(fs, EXT2_ROOT_INO, 0, 0, 0, "a", &dir_a), 0,
		 "mkdir /a");
	CHECK_RC(ext2fs_mkdir2(fs, dir_a, 0, 0, 0, "b", &dir_b), 0,
		 "mkdir /a/b");
	file_ino = alloc_reg_inode(fs);
	CHECK_RC(ext2fs_link(fs, dir_b, "hello.txt", file_ino,
			     EXT2_FT_REG_FILE), 0, "link /a/b/hello.txt");

	/* Overlong target (>= blocksize) rejected */
	memset(long_target, 'x', 1024);
	long_target[1024] = '\0';
	CHECK_RC(ext2fs_symlink(fs, EXT2_ROOT_INO, 0, "too_long", long_target),
		 EXT2_ET_INVALID_ARGUMENT, "symlink >= blocksize rejected");

	/* Fast symlink (< 60 bytes) & duplicate rejection */
	CHECK_RC(ext2fs_symlink(fs, EXT2_ROOT_INO, 0, "fast_file",
				"a/b/hello.txt"), 0, "create fast symlink");
	CHECK_RC(ext2fs_symlink(fs, EXT2_ROOT_INO, 0, "fast_file",
				"a/b/hello.txt"), EXT2_ET_FILE_EXISTS,
		 "duplicate symlink name rejected");
	CHECK_RC(ext2fs_lookup(fs, EXT2_ROOT_INO, "fast_file", 9,
			       NULL, &sym_ino), 0, "lookup fast_file");
	CHECK_RC(ext2fs_read_inode(fs, sym_ino, &inode), 0, "read fast_file");
	CHECK(ext2fs_is_fast_symlink(&inode) == 1, "is_fast_symlink == 1");

	/* Slow block-backed symlink (>= 60 bytes, padded with ././...) */
	memset(med_target, 0, sizeof(med_target));
	while (strlen(med_target) < 64)
		strcat(med_target, "./");
	strcat(med_target, "a/b/hello.txt");
	CHECK_RC(ext2fs_symlink(fs, EXT2_ROOT_INO, 0, "slow_file", med_target),
		 0, "create slow symlink");
	CHECK_RC(ext2fs_lookup(fs, EXT2_ROOT_INO, "slow_file", 9,
			       NULL, &sym_ino), 0, "lookup slow_file");
	CHECK_RC(ext2fs_read_inode(fs, sym_ino, &inode), 0, "read slow_file");
	CHECK(ext2fs_is_fast_symlink(&inode) == 0, "is_fast_symlink == 0");
	CHECK(ext2fs_inode_i_blocks(fs, &inode) == 2, "slow symlink 1 block");

	/* Directory symlink for intermediate traversal + symlink loop */
	CHECK_RC(ext2fs_symlink(fs, EXT2_ROOT_INO, 0, "link_a", "/a"), 0,
		 "create /link_a -> /a");
	CHECK_RC(ext2fs_symlink(fs, EXT2_ROOT_INO, 0, "loop1", "loop2"), 0,
		 "create loop1 -> loop2");
	CHECK_RC(ext2fs_symlink(fs, EXT2_ROOT_INO, 0, "loop2", "loop1"), 0,
		 "create loop2 -> loop1");

	/* ext2fs_namei, ext2fs_namei_follow, ext2fs_follow_link */
	CHECK_RC(ext2fs_namei(fs, EXT2_ROOT_INO, EXT2_ROOT_INO,
			      "/a/b/hello.txt", &resolved), 0,
		 "namei /a/b/hello.txt");
	CHECK(resolved == file_ino, "namei resolved file_ino");

	CHECK_RC(ext2fs_namei(fs, EXT2_ROOT_INO, dir_a, "b/", &resolved), 0,
		 "namei relative trailing slash b/");
	CHECK(resolved == dir_b, "namei b/ -> dir_b");

	CHECK_RC(ext2fs_namei(fs, EXT2_ROOT_INO, EXT2_ROOT_INO,
			      "/link_a/b/hello.txt", &resolved), 0,
		 "namei traverses intermediate symlink");
	CHECK(resolved == file_ino, "intermediate symlink resolved");

	CHECK_RC(ext2fs_namei(fs, EXT2_ROOT_INO, EXT2_ROOT_INO,
			      "/slow_file", &resolved), 0,
		 "namei does not follow terminal symlink");
	CHECK(resolved == sym_ino, "namei returned symlink inode");

	CHECK_RC(ext2fs_namei_follow(fs, EXT2_ROOT_INO, EXT2_ROOT_INO,
				     "/slow_file", &resolved), 0,
		 "namei_follow slow symlink");
	CHECK(resolved == file_ino, "namei_follow resolved slow symlink");

	CHECK_RC(ext2fs_namei_follow(fs, EXT2_ROOT_INO, EXT2_ROOT_INO,
				     "/fast_file", &resolved), 0,
		 "namei_follow fast symlink");
	CHECK(resolved == file_ino, "namei_follow resolved fast symlink");

	CHECK_RC(ext2fs_follow_link(fs, EXT2_ROOT_INO, EXT2_ROOT_INO,
				    file_ino, &resolved), 0,
		 "follow_link on non-symlink");
	CHECK(resolved == file_ino, "follow_link on non-symlink returns self");

	CHECK_RC(ext2fs_namei_follow(fs, EXT2_ROOT_INO, EXT2_ROOT_INO,
				     "/loop1", &resolved),
		 EXT2_ET_SYMLINK_LOOP, "symlink loop detected");

	/* ext2fs_get_pathname */
	CHECK_RC(ext2fs_get_pathname(fs, EXT2_ROOT_INO, EXT2_ROOT_INO, &path),
		 0, "get_pathname root");
	CHECK(strcmp(path, "/") == 0, "root pathname is /");
	ext2fs_free_mem(&path);

	CHECK_RC(ext2fs_get_pathname(fs, dir_b, 0, &path), 0,
		 "get_pathname /a/b");
	CHECK(strcmp(path, "/a/b") == 0, "dir_b pathname is /a/b");
	ext2fs_free_mem(&path);

	CHECK_RC(ext2fs_get_pathname(fs, dir_b, file_ino, &path), 0,
		 "get_pathname /a/b/hello.txt");
	CHECK(strcmp(path, "/a/b/hello.txt") == 0,
	      "file pathname is /a/b/hello.txt");
	ext2fs_free_mem(&path);

	CHECK_RC(ext2fs_get_pathname(fs, dir_b, 99999, &path), 0,
		 "get_pathname missing child");
	CHECK(strcmp(path, "/a/b/???") == 0, "missing child -> /a/b/???");
	ext2fs_free_mem(&path);

	CHECK_RC(ext2fs_get_pathname(fs, file_ino, sym_ino, &path), 0,
		 "get_pathname non-dir parent");
	CHECK(path[0] == '<', "non-dir parent formatted as <dir>/<ino>");
	ext2fs_free_mem(&path);

	/* Orphaned directory (.. inode == 0) produces ".../child" */
	{
		struct dir_walk_info owi;

		CHECK_RC(ext2fs_mkdir2(fs, EXT2_ROOT_INO, 0, 0, 0, NULL,
				       &orphan_dir), 0,
			 "mkdir unlinked dir");
		memset(&owi, 0, sizeof(owi));
		owi.mutate_name = "..";
		owi.new_ino = 0;
		CHECK_RC(ext2fs_dir_iterate2(fs, orphan_dir, 0, NULL,
					     dir_walk_cb, &owi), 0,
			 "zero .. in orphan_dir");
	}
	CHECK_RC(ext2fs_link(fs, orphan_dir, "orphan_f", file_ino,
			     EXT2_FT_REG_FILE), 0, "link in orphan_dir");
	CHECK_RC(ext2fs_get_pathname(fs, orphan_dir, file_ino, &path), 0,
		 "get_pathname in orphan_dir");
	CHECK(strcmp(path, ".../orphan_f") == 0,
	      "orphan_dir pathname is .../orphan_f");
	ext2fs_free_mem(&path);

	teardown_fs(&fs);

	/* Inline-data symlink & fallback to block symlink when > ibody space */
	fs = setup_fs(1024, 512, 128, 256,
		      EXT2_FEATURE_COMPAT_EXT_ATTR,
		      EXT4_FEATURE_INCOMPAT_INLINE_DATA |
		      EXT3_FEATURE_INCOMPAT_EXTENTS |
		      EXT2_FEATURE_INCOMPAT_FILETYPE,
		      EXT4_FEATURE_RO_COMPAT_METADATA_CSUM);
	file_ino = alloc_reg_inode(fs);
	CHECK_RC(ext2fs_link(fs, EXT2_ROOT_INO, "tgt", file_ino,
			     EXT2_FT_REG_FILE | EXT2FS_LINK_EXPAND), 0,
		 "link /tgt");

	memset(med_target, 0, sizeof(med_target));
	while (strlen(med_target) < 70)
		strcat(med_target, "./");
	strcat(med_target, "tgt");
	CHECK_RC(ext2fs_symlink(fs, EXT2_ROOT_INO, 0, "inl_sym", med_target),
		 0, "create inline symlink");
	CHECK_RC(ext2fs_lookup(fs, EXT2_ROOT_INO, "inl_sym", 7,
			       NULL, &sym_ino), 0, "lookup inl_sym");
	CHECK_RC(ext2fs_read_inode(fs, sym_ino, &inode), 0, "read inl_sym");
	CHECK((inode.i_flags & EXT4_INLINE_DATA_FL) != 0,
	      "73B symlink stored as inline data");
	CHECK_RC(ext2fs_follow_link(fs, EXT2_ROOT_INO, EXT2_ROOT_INO,
				    sym_ino, &resolved), 0,
		 "follow_link inline symlink");
	CHECK(resolved == file_ino, "inline symlink resolved to /tgt");

	memset(big_target, 0, sizeof(big_target));
	while (strlen(big_target) < 220)
		strcat(big_target, "./");
	strcat(big_target, "tgt");
#if (SIZEOF_TIME_T > 4)
	fs->now = 3000000000LL;		/* 2065-01-24, 0xb2d05e00 */
#endif
	CHECK_RC(ext2fs_symlink(fs, EXT2_ROOT_INO, 0, "fallback_sym",
				big_target), 0,
		 "create >ibody symlink falling back to block");
	CHECK_RC(ext2fs_lookup(fs, EXT2_ROOT_INO, "fallback_sym", 12,
			       NULL, &sym_ino), 0, "lookup fallback_sym");
	CHECK_RC(ext2fs_read_inode(fs, sym_ino, &inode), 0,
		 "read fallback_sym");
	CHECK((inode.i_flags & EXT4_INLINE_DATA_FL) == 0 &&
	      ext2fs_inode_i_blocks(fs, &inode) == 2,
	      "223B symlink fell back to slow block storage");
	CHECK_RC(ext2fs_follow_link(fs, EXT2_ROOT_INO, EXT2_ROOT_INO,
				    sym_ino, &resolved), 0,
		 "follow_link fallback symlink");
	CHECK(resolved == file_ino, "fallback symlink resolved to /tgt");
#if (SIZEOF_TIME_T > 4)
	/* The fallback must not lose the epoch bits of the timestamps */
	{
		struct ext2_inode_large large;

		memset(&large, 0, sizeof(large));
		CHECK_RC(ext2fs_read_inode_full(fs, sym_ino, EXT2_INODE(&large),
						sizeof(large)), 0,
			 "read_inode_full fallback_sym");
		CHECK(large.i_atime == 0xb2d05e00U &&
		      large.i_atime_extra == 1 &&
		      large.i_ctime == 0xb2d05e00U &&
		      large.i_ctime_extra == 1 &&
		      large.i_mtime == 0xb2d05e00U &&
		      large.i_mtime_extra == 1 &&
		      large.i_crtime == 0xb2d05e00U &&
		      large.i_crtime_extra == 1,
		      "fallback symlink has post-2038 timestamps");
	}
#endif

	teardown_fs(&fs);
	printf("  test_symlinks_namei_and_pathname: ok\n");
}

/*
 * ext2fs_follow_link() on corrupted symlinks: the target may only be
 * read from where the inode says it is, and only as far as i_size
 * bytes of a buffer which is large enough.
 */
static void test_follow_corrupt_symlinks(void)
{
	ext2_filsys		fs;
	ext2_ino_t		dir_a = 0, dir_b = 0, file_ino;
	ext2_ino_t		sym_ino = 0, resolved = 0;
	struct ext2_inode	inode;
	blk64_t			uninit_blk = 0;
	char			target[200], *buf = NULL;
	__u32			size;

	/* Slow symlink on a block-mapped filesystem */
	fs = setup_fs(1024, 1024, 256, 256,
		      EXT2_FEATURE_COMPAT_EXT_ATTR,
		      EXT2_FEATURE_INCOMPAT_FILETYPE, 0);
	CHECK_RC(ext2fs_mkdir2(fs, EXT2_ROOT_INO, 0, 0, 0, "a", &dir_a), 0,
		 "mkdir /a");
	CHECK_RC(ext2fs_mkdir2(fs, dir_a, 0, 0, 0, "b", &dir_b), 0,
		 "mkdir /a/b");
	file_ino = alloc_reg_inode(fs);
	CHECK_RC(ext2fs_link(fs, dir_b, "hello.txt", file_ino,
			     EXT2_FT_REG_FILE), 0, "link /a/b/hello.txt");
	memset(target, 0, sizeof(target));
	while (strlen(target) < 64)
		strcat(target, "./");
	strcat(target, "a/b/hello.txt");
	CHECK_RC(ext2fs_symlink(fs, EXT2_ROOT_INO, 0, "slow", target), 0,
		 "create slow symlink");
	CHECK_RC(ext2fs_lookup(fs, EXT2_ROOT_INO, "slow", 4, NULL, &sym_ino),
		 0, "lookup slow");
	CHECK_RC(ext2fs_follow_link(fs, EXT2_ROOT_INO, EXT2_ROOT_INO,
				    sym_ino, &resolved), 0,
		 "follow intact slow symlink");
	CHECK(resolved == file_ino, "intact slow symlink -> hello.txt");
	CHECK_RC(ext2fs_read_inode(fs, sym_ino, &inode), 0, "read slow");
	size = inode.i_size;

	/* Empty target */
	inode.i_size = 0;
	CHECK_RC(ext2fs_write_inode(fs, sym_ino, &inode), 0,
		 "set i_size to 0");
	CHECK_RC(ext2fs_follow_link(fs, EXT2_ROOT_INO, EXT2_ROOT_INO,
				    sym_ino, &resolved),
		 EXT2_ET_INODE_CORRUPTED, "slow symlink with i_size 0");

	/* i_size larger than the block holding the target */
	inode.i_size = 4 * fs->blocksize;
	CHECK_RC(ext2fs_write_inode(fs, sym_ino, &inode), 0,
		 "set i_size > blocksize");
	CHECK_RC(ext2fs_follow_link(fs, EXT2_ROOT_INO, EXT2_ROOT_INO,
				    sym_ino, &resolved),
		 EXT2_ET_INODE_CORRUPTED,
		 "slow symlink with i_size > blocksize");
	inode.i_size = size;

	/* Block number beyond the end of the filesystem */
	inode.i_block[0] = ext2fs_blocks_count(fs->super) + 10;
	CHECK_RC(ext2fs_write_inode(fs, sym_ino, &inode), 0,
		 "set out of range block");
	CHECK_RC(ext2fs_follow_link(fs, EXT2_ROOT_INO, EXT2_ROOT_INO,
				    sym_ino, &resolved),
		 EXT2_ET_INODE_CORRUPTED, "slow symlink block out of range");

	/* No block at all, while physical block 0 contains a valid target */
	inode.i_block[0] = 0;
	CHECK_RC(ext2fs_write_inode(fs, sym_ino, &inode), 0,
		 "unmap symlink block");
	CHECK_RC(ext2fs_get_memzero(fs->blocksize, &buf), 0, "alloc buf");
	strcpy(buf, target);
	CHECK_RC(io_channel_write_blk64(fs->io, 0, 1, buf), 0,
		 "write target to block 0");
	CHECK_RC(ext2fs_follow_link(fs, EXT2_ROOT_INO, EXT2_ROOT_INO,
				    sym_ino, &resolved),
		 EXT2_ET_INODE_CORRUPTED, "slow symlink without a block");
	ext2fs_free_mem(&buf);
	teardown_fs(&fs);

	/* Inline-data symlink whose i_size doesn't match its inline data */
	fs = setup_fs(1024, 512, 128, 256,
		      EXT2_FEATURE_COMPAT_EXT_ATTR,
		      EXT4_FEATURE_INCOMPAT_INLINE_DATA |
		      EXT3_FEATURE_INCOMPAT_EXTENTS |
		      EXT2_FEATURE_INCOMPAT_FILETYPE,
		      EXT4_FEATURE_RO_COMPAT_METADATA_CSUM);
	file_ino = alloc_reg_inode(fs);
	CHECK_RC(ext2fs_link(fs, EXT2_ROOT_INO, "tgt", file_ino,
			     EXT2_FT_REG_FILE | EXT2FS_LINK_EXPAND), 0,
		 "link /tgt");
	memset(target, 0, sizeof(target));
	while (strlen(target) < 70)
		strcat(target, "./");
	strcat(target, "tgt");
	CHECK_RC(ext2fs_symlink(fs, EXT2_ROOT_INO, 0, "inl", target), 0,
		 "create inline symlink");
	CHECK_RC(ext2fs_lookup(fs, EXT2_ROOT_INO, "inl", 3, NULL, &sym_ino),
		 0, "lookup inl");
	CHECK_RC(ext2fs_read_inode(fs, sym_ino, &inode), 0, "read inl");
	CHECK((inode.i_flags & EXT4_INLINE_DATA_FL) != 0,
	      "symlink stored as inline data");
	inode.i_size = 64;
	CHECK_RC(ext2fs_write_inode(fs, sym_ino, &inode), 0,
		 "set i_size < inline data size");
	CHECK_RC(ext2fs_follow_link(fs, EXT2_ROOT_INO, EXT2_ROOT_INO,
				    sym_ino, &resolved), 0,
		 "inline symlink with i_size < inline data size does not overflow");
	inode.i_size = strlen(target) + 1;
	CHECK_RC(ext2fs_write_inode(fs, sym_ino, &inode), 0,
		 "set i_size > inline data size");
	CHECK_RC(ext2fs_follow_link(fs, EXT2_ROOT_INO, EXT2_ROOT_INO,
				    sym_ino, &resolved),
		 EXT2_ET_INODE_CORRUPTED,
		 "inline symlink with i_size > inline data size");
	inode.i_size = 0;
	CHECK_RC(ext2fs_write_inode(fs, sym_ino, &inode), 0,
		 "set i_size to 0");
	CHECK_RC(ext2fs_follow_link(fs, EXT2_ROOT_INO, EXT2_ROOT_INO,
				    sym_ino, &resolved),
		 EXT2_ET_INODE_CORRUPTED, "inline symlink with i_size 0");

	/* Slow extent-mapped symlink whose block is marked UNINIT */
	memset(target, 0, sizeof(target));
	while (strlen(target) < 170)
		strcat(target, "./");
	strcat(target, "tgt");
	CHECK_RC(ext2fs_symlink(fs, EXT2_ROOT_INO, 0, "uninit_sym", target), 0,
		 "create slow extent symlink");
	CHECK_RC(ext2fs_lookup(fs, EXT2_ROOT_INO, "uninit_sym", 10, NULL,
			       &sym_ino), 0, "lookup uninit_sym");
	CHECK_RC(ext2fs_read_inode(fs, sym_ino, &inode), 0, "read uninit_sym");
	CHECK_RC(ext2fs_bmap2(fs, sym_ino, &inode, NULL, 0, 0, NULL,
			      &uninit_blk), 0, "bmap uninit_sym");
	CHECK_RC(ext2fs_bmap2(fs, sym_ino, &inode, NULL,
			      BMAP_SET | BMAP_UNINIT, 0, NULL, &uninit_blk), 0,
		 "mark uninit_sym lblk 0 UNINIT");
	CHECK_RC(ext2fs_write_inode(fs, sym_ino, &inode), 0,
		 "write uninit_sym");
	CHECK_RC(ext2fs_follow_link(fs, EXT2_ROOT_INO, EXT2_ROOT_INO,
				    sym_ino, &resolved),
		 EXT2_ET_INODE_CORRUPTED,
		 "slow symlink with UNINIT extent rejected");
	teardown_fs(&fs);
	printf("  test_follow_corrupt_symlinks: ok\n");
}

int main(int argc EXT2FS_ATTR((unused)), char *argv[] EXT2FS_ATTR((unused)))
{
	add_error_table(&et_ext2_error_table);
	printf("Running tst_dir unit tests...\n");

	test_dirblock_and_reclen();
	test_mkdir_and_expanddir();
	test_mkdir_inline_data_init_failure();
	test_link_unlink_and_iterate();
	test_htree_dx_link();
	test_link_merges_unused_entries();
	test_htree_split_leaf_edge_cases();
	test_htree_split_leaf_short_tail();
	test_link_append_fallback();
	test_unlink_64k_block();
	test_symlinks_namei_and_pathname();
	test_follow_corrupt_symlinks();

	remove_error_table(&et_ext2_error_table);
	printf("tst_dir: %d checks run, %d failed\n", test_count, fail_count);
	return fail_count ? 1 : 0;
}
