/*
 * tst_bitmaps.c
 *
 * Copyright (C) 2011 Theodore Ts'o.
 *
 * %Begin-Header%
 * This file may be redistributed under the terms of the GNU Library
 * General Public License, version 2.
 * %End-Header%
 */

#include "config.h"
#include <unistd.h>
#include <stdlib.h>
#include <stdio.h>
#ifdef HAVE_GETOPT_H
#include <getopt.h>
#endif
#include <string.h>
#include <fcntl.h>
#include <time.h>
#include <sys/stat.h>
#include <sys/types.h>
#include "ss/ss.h"

#include "ext2_fs.h"
#include "ext2fs.h"
#include "ext2fsP.h"

extern ss_request_table tst_bitmaps_cmds;

static char subsystem_name[] = "tst_bitmaps";
static char version[] = "1.0";

ext2_filsys	test_fs;
int		exit_status = 0;
static unsigned int saved_type = EXT2FS_BMAP64_BITARRAY;
static int	saved_flags = EXT2_FLAG_64BITS;
static unsigned int saved_first_data_block = 0;

static int source_file(const char *cmd_file, int sci_idx)
{
	FILE		*f;
	char		buf[256];
	char		*cp;
	int		retval;
	int 		noecho;

	if (strcmp(cmd_file, "-") == 0)
		f = stdin;
	else {
		f = fopen(cmd_file, "r");
		if (!f) {
			perror(cmd_file);
			exit(1);
		}
	}
	fflush(stdout);
	fflush(stderr);
	setbuf(stdout, NULL);
	setbuf(stderr, NULL);
	while (!feof(f)) {
		if (fgets(buf, sizeof(buf), f) == NULL)
			break;
		if (buf[0] == '#')
			continue;
		noecho = 0;
		if (buf[0] == '-') {
			noecho = 1;
			buf[0] = ' ';
		}
		cp = strchr(buf, '\n');
		if (cp)
			*cp = 0;
		cp = strchr(buf, '\r');
		if (cp)
			*cp = 0;
		if (!noecho)
			printf("%s: %s\n", subsystem_name, buf);
		retval = ss_execute_line(sci_idx, buf);
		if (retval) {
			ss_perror(sci_idx, retval, buf);
			exit_status++;
		}
	}
	return exit_status;
}


/*
 * This function resets the libc getopt() function, which keeps
 * internal state.  Bad design!  Stupid libc API designers!  No
 * biscuit!
 *
 * BSD-derived getopt() functions require that optind be reset to 1 in
 * order to reset getopt() state.  This used to be generally accepted
 * way of resetting getopt().  However, glibc's getopt()
 * has additional getopt() state beyond optind, and requires that
 * optind be set zero to reset its state.  So the unfortunate state of
 * affairs is that BSD-derived versions of getopt() misbehave if
 * optind is set to 0 in order to reset getopt(), and glibc's getopt()
 * will core dump if optind is set 1 in order to reset getopt().
 *
 * More modern versions of BSD require that optreset be set to 1 in
 * order to reset getopt().   Sigh.  Standards, anyone?
 *
 * We hide the hair here.
 */
void reset_getopt(void)
{
#if defined(__GLIBC__) || defined(__linux__)
	optind = 0;
#else
	optind = 1;
#endif
#ifdef HAVE_OPTRESET
	optreset = 1;		/* Makes BSD getopt happy */
#endif
}

/*
 * This function will convert a string to an unsigned long, printing
 * an error message if it fails, and returning success or failure in err.
 */
unsigned long parse_ulong(const char *str, const char *cmd,
			  const char *descr, int *err)
{
	char		*tmp;
	unsigned long	ret;

	ret = strtoul(str, &tmp, 0);
	if (*tmp == 0) {
		if (err)
			*err = 0;
		return ret;
	}
	com_err(cmd, 0, "Bad %s - %s", descr, str);
	if (err)
		*err = 1;
	else
		exit(1);
	return 0;
}


int check_fs_open(const char *name)
{
	if (!test_fs) {
		com_err(name, 0, "Filesystem not open");
		return 1;
	}
	return 0;
}

static void setup_filesystem(const char *name,
			     unsigned int blocks, unsigned int inodes,
			     unsigned int first_data_block,
			     unsigned int type, int flags)
{
	struct ext2_super_block param;
	errcode_t retval;

	memset(&param, 0, sizeof(param));
	ext2fs_blocks_count_set(&param, blocks);
	param.s_inodes_count = inodes;
	if (first_data_block)
		param.s_first_data_block = first_data_block;

	retval = ext2fs_initialize("test fs", flags, &param,
				   test_io_manager, &test_fs);

	if (retval) {
		com_err(name, retval, "while initializing filesystem");
		return;
	}
	test_fs->default_bitmap_type = type;
	ext2fs_free_block_bitmap(test_fs->block_map);
	test_fs->block_map = 0;
	ext2fs_free_inode_bitmap(test_fs->inode_map);
	test_fs->inode_map = 0;
	retval = ext2fs_allocate_block_bitmap(test_fs, "block bitmap",
					      &test_fs->block_map);
	if (retval) {
		com_err(name, retval, "while allocating block bitmap");
		goto errout;
	}
	retval = ext2fs_allocate_inode_bitmap(test_fs, "inode bitmap",
					      &test_fs->inode_map);
	if (retval) {
		com_err(name, retval, "while allocating inode bitmap");
		goto errout;
	}
	return;

errout:
	ext2fs_close_free(&test_fs);
}

void setup_cmd(int argc, ss_argv_t argv,
	       int sci_idx EXT2FS_ATTR((unused)),
	       void *infop EXT2FS_ATTR((unused)))
{
	int		c, err;
	unsigned int	blocks = 128;
	unsigned int	inodes = 0;
	unsigned int	first_data_block = saved_first_data_block;
	unsigned int	type = saved_type;
	int		flags = saved_flags;

	if (test_fs)
		ext2fs_close_free(&test_fs);

	reset_getopt();
	while ((c = getopt(argc, argv, "b:d:i:lt:")) != EOF) {
		switch (c) {
		case 'b':
			blocks = parse_ulong(optarg, argv[0],
					     "number of blocks", &err);
			if (err)
				return;
			break;
		case 'd':
			first_data_block = parse_ulong(optarg, argv[0],
						       "first data block",
						       &err);
			if (err)
				return;
			break;
		case 'i':
			inodes = parse_ulong(optarg, argv[0],
					     "number of blocks", &err);
			if (err)
				return;
			break;
		case 'l':	/* Legacy bitmaps */
			flags = 0;
			break;
		case 't':
			type = parse_ulong(optarg, argv[0],
					   "bitmap backend type", &err);
			if (err)
				return;
			break;
		default:
			fprintf(stderr, "%s: usage: setup [-b blocks] "
				"[-d first_data_block] [-i inodes] "
				"[-t type]\n", argv[0]);
			return;
		}
	}
	setup_filesystem(argv[0], blocks, inodes, first_data_block,
			 type, flags);
}

void close_cmd(int argc, char **argv, int sci_idx EXT2FS_ATTR((unused)),
	       void *infop EXT2FS_ATTR((unused)))
{
	if (check_fs_open(argv[0]))
		return;

	ext2fs_close_free(&test_fs);
}


void dump_bitmap(ext2fs_generic_bitmap bmap, unsigned int start, unsigned num)
{
	unsigned char	*buf;
	errcode_t	retval;
	int		i, len = (num + 7) / 8;

	buf = malloc(len ? len : 1);
	if (!buf) {
		com_err("dump_bitmap", 0, "couldn't allocate buffer");
		return;
	}
	/* Poison the buffer: get_range must initialize all of it */
	memset(buf, 0xff, len);
	retval = ext2fs_get_generic_bmap_range(bmap, (__u64) start, num, buf);
	if (retval) {
		com_err("dump_bitmap", retval, 
			"while calling ext2fs_generic_bmap_range");
		free(buf);
		return;
	}
	for (i=0; i < len; i++)
		printf("%02x", buf[i]);
	printf("\n");
	printf("bits set: %u\n", ext2fs_bitcount(buf, len));
	free(buf);
}

void dump_inode_bitmap_cmd(int argc, ss_argv_t argv,
			   int sci_idx EXT2FS_ATTR((unused)),
			   void *infop EXT2FS_ATTR((unused)))
{
	if (check_fs_open(argv[0]))
		return;

	printf("inode bitmap: ");
	dump_bitmap(test_fs->inode_map, 1, test_fs->super->s_inodes_count);
}
	
void dump_block_bitmap_cmd(int argc, ss_argv_t argv,
			   int sci_idx EXT2FS_ATTR((unused)),
			   void *infop EXT2FS_ATTR((unused)))
{
	if (check_fs_open(argv[0]))
		return;

	printf("block bitmap: ");
	dump_bitmap(test_fs->block_map, test_fs->super->s_first_data_block,
		    ext2fs_blocks_count(test_fs->super) -
		    test_fs->super->s_first_data_block);
}
	
void do_setb(int argc, ss_argv_t argv,
	     int sci_idx EXT2FS_ATTR((unused)),
	     void *infop EXT2FS_ATTR((unused)))
{
	unsigned int block, num;
	int err;
	int test_result, op_result;

	if (check_fs_open(argv[0]))
		return;

	if (argc != 2 && argc != 3) {
		com_err(argv[0], 0, "Usage: setb <block> [num]");
		return;
	}

	block = parse_ulong(argv[1], argv[0], "block", &err);
	if (err)
		return;

	if (argc == 3) {
		num = parse_ulong(argv[2], argv[0], "num", &err);
		if (err)
			return;

		ext2fs_mark_block_bitmap_range2(test_fs->block_map,
						block, num);
		printf("Marking blocks %u to %u\n", block, block + num - 1);
		return;
	}

	test_result = ext2fs_test_block_bitmap2(test_fs->block_map, block);
	op_result = ext2fs_mark_block_bitmap2(test_fs->block_map, block);
	printf("Setting block %u, was %s before\n", block, op_result ?
	       "set" : "clear");
	if (!test_result != !op_result)
		com_err(argv[0], 0, "*ERROR* test_result different! (%d, %d)",
			test_result, op_result);
}

void do_clearb(int argc, ss_argv_t argv,
	       int sci_idx EXT2FS_ATTR((unused)),
	       void *infop EXT2FS_ATTR((unused)))
{
	unsigned int block, num;
	int err;
	int test_result, op_result;

	if (check_fs_open(argv[0]))
		return;

	if (argc != 2 && argc != 3) {
		com_err(argv[0], 0, "Usage: clearb <block> [num]");
		return;
	}

	block = parse_ulong(argv[1], argv[0], "block", &err);
	if (err)
		return;

	if (argc == 3) {
		num = parse_ulong(argv[2], argv[0], "num", &err);
		if (err)
			return;

		ext2fs_unmark_block_bitmap_range2(test_fs->block_map,
						block, num);
		printf("Clearing blocks %u to %u\n", block, block + num - 1);
		return;
	}

	test_result = ext2fs_test_block_bitmap2(test_fs->block_map, block);
	op_result = ext2fs_unmark_block_bitmap2(test_fs->block_map, block);
	printf("Clearing block %u, was %s before\n", block, op_result ?
	       "set" : "clear");
	if (!test_result != !op_result)
		com_err(argv[0], 0, "*ERROR* test_result different! (%d, %d)",
			test_result, op_result);
}

void do_testb(int argc, ss_argv_t argv,
	      int sci_idx EXT2FS_ATTR((unused)),
	      void *infop EXT2FS_ATTR((unused)))
{
	unsigned int block, num;
	int err;
	int test_result;

	if (check_fs_open(argv[0]))
		return;

	if (argc != 2 && argc != 3) {
		com_err(argv[0], 0, "Usage: testb <block> [num]");
		return;
	}

	block = parse_ulong(argv[1], argv[0], "block", &err);
	if (err)
		return;

	if (argc == 3) {
		num = parse_ulong(argv[2], argv[0], "num", &err);
		if (err)
			return;

		test_result =
			ext2fs_test_block_bitmap_range2(test_fs->block_map,
							block, num);
		printf("Blocks %u to %u are %sall clear.\n",
		       block, block + num - 1, test_result ? "" : "NOT ");
		return;
	}

	test_result = ext2fs_test_block_bitmap2(test_fs->block_map, block);
	printf("Block %u is %s\n", block, test_result ? "set" : "clear");
}

void do_ffzb(int argc, ss_argv_t argv,
	     int sci_idx EXT2FS_ATTR((unused)),
	     void *infop EXT2FS_ATTR((unused)))
{
	unsigned int start, end;
	int err;
	errcode_t retval;
	blk64_t out;

	if (check_fs_open(argv[0]))
		return;

	if (argc != 3 && argc != 3) {
		com_err(argv[0], 0, "Usage: ffzb <start> <end>");
		return;
	}

	start = parse_ulong(argv[1], argv[0], "start", &err);
	if (err)
		return;

	end = parse_ulong(argv[2], argv[0], "end", &err);
	if (err)
		return;

	retval = ext2fs_find_first_zero_block_bitmap2(test_fs->block_map,
						      start, end, &out);
	if (retval) {
		printf("ext2fs_find_first_zero_block_bitmap2() returned %s\n",
		       error_message(retval));
		return;
	}
	printf("First unmarked block is %llu\n", (unsigned long long) out);
}

void do_ffsb(int argc, ss_argv_t argv,
	     int sci_idx EXT2FS_ATTR((unused)),
	     void *infop EXT2FS_ATTR((unused)))
{
	unsigned int start, end;
	int err;
	errcode_t retval;
	blk64_t out;

	if (check_fs_open(argv[0]))
		return;

	if (argc != 3 && argc != 3) {
		com_err(argv[0], 0, "Usage: ffsb <start> <end>");
		return;
	}

	start = parse_ulong(argv[1], argv[0], "start", &err);
	if (err)
		return;

	end = parse_ulong(argv[2], argv[0], "end", &err);
	if (err)
		return;

	retval = ext2fs_find_first_set_block_bitmap2(test_fs->block_map,
						      start, end, &out);
	if (retval) {
		printf("ext2fs_find_first_set_block_bitmap2() returned %s\n",
		       error_message(retval));
		return;
	}
	printf("First marked block is %llu\n", (unsigned long long) out);
}


void do_zerob(int argc, ss_argv_t argv,
	      int sci_idx EXT2FS_ATTR((unused)),
	      void *infop EXT2FS_ATTR((unused)))
{
	if (check_fs_open(argv[0]))
		return;

	printf("Clearing block bitmap.\n");
	ext2fs_clear_block_bitmap(test_fs->block_map);
}

void do_seti(int argc, ss_argv_t argv,
	     int sci_idx EXT2FS_ATTR((unused)),
	     void *infop EXT2FS_ATTR((unused)))
{
	unsigned int inode;
	int err;
	int test_result, op_result;

	if (check_fs_open(argv[0]))
		return;

	if (argc != 2) {
		com_err(argv[0], 0, "Usage: seti <inode>");
		return;
	}

	inode = parse_ulong(argv[1], argv[0], "inode", &err);
	if (err)
		return;

	test_result = ext2fs_test_inode_bitmap2(test_fs->inode_map, inode);
	op_result = ext2fs_mark_inode_bitmap2(test_fs->inode_map, inode);
	printf("Setting inode %u, was %s before\n", inode, op_result ?
	       "set" : "clear");
	if (!test_result != !op_result) {
		com_err(argv[0], 0, "*ERROR* test_result different! (%d, %d)",
			test_result, op_result);
		exit_status++;
	}
}

void do_cleari(int argc, ss_argv_t argv,
	       int sci_idx EXT2FS_ATTR((unused)),
	       void *infop EXT2FS_ATTR((unused)))
{
	unsigned int inode;
	int err;
	int test_result, op_result;

	if (check_fs_open(argv[0]))
		return;

	if (argc != 2) {
		com_err(argv[0], 0, "Usage: clearb <inode>");
		return;
	}

	inode = parse_ulong(argv[1], argv[0], "inode", &err);
	if (err)
		return;

	test_result = ext2fs_test_inode_bitmap2(test_fs->inode_map, inode);
	op_result = ext2fs_unmark_inode_bitmap2(test_fs->inode_map, inode);
	printf("Clearing inode %u, was %s before\n", inode, op_result ?
	       "set" : "clear");
	if (!test_result != !op_result) {
		com_err(argv[0], 0, "*ERROR* test_result different! (%d, %d)",
			test_result, op_result);
		exit_status++;
	}
}

void do_testi(int argc, ss_argv_t argv,
	      int sci_idx EXT2FS_ATTR((unused)),
	      void *infop EXT2FS_ATTR((unused)))
{
	unsigned int inode;
	int err;
	int test_result;

	if (check_fs_open(argv[0]))
		return;

	if (argc != 2) {
		com_err(argv[0], 0, "Usage: testb <inode>");
		return;
	}

	inode = parse_ulong(argv[1], argv[0], "inode", &err);
	if (err)
		return;

	test_result = ext2fs_test_inode_bitmap2(test_fs->inode_map, inode);
	printf("Inode %u is %s\n", inode, test_result ? "set" : "clear");
}

void do_ffzi(int argc, ss_argv_t argv,
	     int sci_idx EXT2FS_ATTR((unused)),
	     void *infop EXT2FS_ATTR((unused)))
{
	unsigned int start, end;
	int err;
	errcode_t retval;
	ext2_ino_t out;

	if (check_fs_open(argv[0]))
		return;

	if (argc != 3 && argc != 3) {
		com_err(argv[0], 0, "Usage: ffzi <start> <end>");
		return;
	}

	start = parse_ulong(argv[1], argv[0], "start", &err);
	if (err)
		return;

	end = parse_ulong(argv[2], argv[0], "end", &err);
	if (err)
		return;

	retval = ext2fs_find_first_zero_inode_bitmap2(test_fs->inode_map,
						      start, end, &out);
	if (retval) {
		printf("ext2fs_find_first_zero_inode_bitmap2() returned %s\n",
		       error_message(retval));
		return;
	}
	printf("First unmarked inode is %u\n", out);
}

void do_ffsi(int argc, ss_argv_t argv,
	     int sci_idx EXT2FS_ATTR((unused)),
	     void *infop EXT2FS_ATTR((unused)))
{
	unsigned int start, end;
	int err;
	errcode_t retval;
	ext2_ino_t out;

	if (check_fs_open(argv[0]))
		return;

	if (argc != 3 && argc != 3) {
		com_err(argv[0], 0, "Usage: ffsi <start> <end>");
		return;
	}

	start = parse_ulong(argv[1], argv[0], "start", &err);
	if (err)
		return;

	end = parse_ulong(argv[2], argv[0], "end", &err);
	if (err)
		return;

	retval = ext2fs_find_first_set_inode_bitmap2(test_fs->inode_map,
						     start, end, &out);
	if (retval) {
		printf("ext2fs_find_first_set_inode_bitmap2() returned %s\n",
		       error_message(retval));
		return;
	}
	printf("First marked inode is %u\n", out);
}

void do_zeroi(int argc, ss_argv_t argv,
	      int sci_idx EXT2FS_ATTR((unused)),
	      void *infop EXT2FS_ATTR((unused)))
{
	if (check_fs_open(argv[0]))
		return;

	printf("Clearing inode bitmap.\n");
	ext2fs_clear_inode_bitmap(test_fs->inode_map);
}

void do_copy_cmp(int argc EXT2FS_ATTR((unused)), ss_argv_t argv,
		 int sci_idx EXT2FS_ATTR((unused)),
		 void *infop EXT2FS_ATTR((unused)))
{
	ext2fs_block_bitmap bcopy = NULL;
	ext2fs_inode_bitmap icopy = NULL;
	errcode_t retval;

	if (check_fs_open(argv[0]))
		return;

	retval = ext2fs_copy_bitmap(test_fs->block_map, &bcopy);
	if (retval) {
		com_err(argv[0], retval, "copying block bitmap");
		exit_status++;
		return;
	}
	retval = ext2fs_copy_bitmap(test_fs->inode_map, &icopy);
	if (retval) {
		com_err(argv[0], retval, "copying inode bitmap");
		ext2fs_free_block_bitmap(bcopy);
		exit_status++;
		return;
	}

	retval = ext2fs_compare_block_bitmap(test_fs->block_map, bcopy);
	if (retval) {
		com_err(argv[0], retval, "comparing identical block bitmaps");
		exit_status++;
	}
	retval = ext2fs_compare_inode_bitmap(test_fs->inode_map, icopy);
	if (retval) {
		com_err(argv[0], retval, "comparing identical inode bitmaps");
		exit_status++;
	}

	/* Flip interior bit 3 in both copies and verify mismatch error codes */
	if (ext2fs_test_block_bitmap2(bcopy, 3))
		ext2fs_unmark_block_bitmap2(bcopy, 3);
	else
		ext2fs_mark_block_bitmap2(bcopy, 3);
	retval = ext2fs_compare_block_bitmap(test_fs->block_map, bcopy);
	if (retval != EXT2_ET_NEQ_BLOCK_BITMAP) {
		com_err(argv[0], retval, "expected EXT2_ET_NEQ_BLOCK_BITMAP");
		exit_status++;
	}

	if (ext2fs_test_inode_bitmap2(icopy, 3))
		ext2fs_unmark_inode_bitmap2(icopy, 3);
	else
		ext2fs_mark_inode_bitmap2(icopy, 3);
	retval = ext2fs_compare_inode_bitmap(test_fs->inode_map, icopy);
	if (retval != EXT2_ET_NEQ_INODE_BITMAP) {
		com_err(argv[0], retval, "expected EXT2_ET_NEQ_INODE_BITMAP");
		exit_status++;
	}

	ext2fs_free_block_bitmap(bcopy);
	ext2fs_free_inode_bitmap(icopy);
	printf("Copy and compare block/inode bitmaps: OK\n");
}

void do_fudge_b(int argc, ss_argv_t argv,
		int sci_idx EXT2FS_ATTR((unused)),
		void *infop EXT2FS_ATTR((unused)))
{
	unsigned int end;
	int err;
	blk64_t oend = 0;
	errcode_t retval;

	if (check_fs_open(argv[0]))
		return;
	if (argc != 2) {
		com_err(argv[0], 0, "Usage: fudge_b <end>");
		exit_status++;
		return;
	}
	end = parse_ulong(argv[1], argv[0], "end", &err);
	if (err)
		return;
	retval = ext2fs_fudge_block_bitmap_end2(test_fs->block_map, end, &oend);
	if (retval) {
		printf("fudge_b(%u) returned %s\n", end, error_message(retval));
		return;
	}
	printf("Fudged block bitmap end from %llu to %llu\n",
	       (unsigned long long) oend,
	       (unsigned long long) ext2fs_get_block_bitmap_end2(
		       test_fs->block_map));
}

void do_fudge_i(int argc, ss_argv_t argv,
		int sci_idx EXT2FS_ATTR((unused)),
		void *infop EXT2FS_ATTR((unused)))
{
	unsigned int end;
	int err;
	ext2_ino_t oend = 0;
	errcode_t retval;

	if (check_fs_open(argv[0]))
		return;
	if (argc != 2) {
		com_err(argv[0], 0, "Usage: fudge_i <end>");
		exit_status++;
		return;
	}
	end = parse_ulong(argv[1], argv[0], "end", &err);
	if (err)
		return;
	retval = ext2fs_fudge_inode_bitmap_end(test_fs->inode_map, end, &oend);
	if (retval) {
		printf("fudge_i(%u) returned %s\n", end, error_message(retval));
		return;
	}
	printf("Fudged inode bitmap end from %u to %llu\n", oend,
	       (unsigned long long) ext2fs_get_inode_bitmap_end2(
		       test_fs->inode_map));
}

void do_resize_b(int argc, ss_argv_t argv,
		 int sci_idx EXT2FS_ATTR((unused)),
		 void *infop EXT2FS_ATTR((unused)))
{
	unsigned int new_end, new_real_end;
	int err;
	errcode_t retval;

	if (check_fs_open(argv[0]))
		return;
	if (argc != 3) {
		com_err(argv[0], 0, "Usage: resize_b <new_end> <new_real_end>");
		exit_status++;
		return;
	}
	new_end = parse_ulong(argv[1], argv[0], "new_end", &err);
	if (err)
		return;
	new_real_end = parse_ulong(argv[2], argv[0], "new_real_end", &err);
	if (err)
		return;
	retval = ext2fs_resize_block_bitmap2(new_end, new_real_end,
					     test_fs->block_map);
	if (retval) {
		com_err(argv[0], retval, "resizing block bitmap");
		exit_status++;
		return;
	}
	ext2fs_blocks_count_set(test_fs->super, new_end + 1);
	printf("Resized block bitmap to end=%u, real_end=%u\n",
	       new_end, new_real_end);
}

void do_resize_i(int argc, ss_argv_t argv,
		 int sci_idx EXT2FS_ATTR((unused)),
		 void *infop EXT2FS_ATTR((unused)))
{
	unsigned int new_end, new_real_end;
	int err;
	errcode_t retval;

	if (check_fs_open(argv[0]))
		return;
	if (argc != 3) {
		com_err(argv[0], 0, "Usage: resize_i <new_end> <new_real_end>");
		exit_status++;
		return;
	}
	new_end = parse_ulong(argv[1], argv[0], "new_end", &err);
	if (err)
		return;
	new_real_end = parse_ulong(argv[2], argv[0], "new_real_end", &err);
	if (err)
		return;
	retval = ext2fs_resize_inode_bitmap2(new_end, new_real_end,
					     test_fs->inode_map);
	if (retval) {
		com_err(argv[0], retval, "resizing inode bitmap");
		exit_status++;
		return;
	}
	test_fs->super->s_inodes_count = new_end;
	printf("Resized inode bitmap to end=%u, real_end=%u\n",
	       new_end, new_real_end);
}

void do_pad_b(int argc, ss_argv_t argv,
	      int sci_idx EXT2FS_ATTR((unused)),
	      void *infop EXT2FS_ATTR((unused)))
{
	unsigned int num;
	int err;

	if (check_fs_open(argv[0]))
		return;
	if (argc != 2) {
		com_err(argv[0], 0, "Usage: pad_b <dump_bits>");
		exit_status++;
		return;
	}
	num = parse_ulong(argv[1], argv[0], "dump_bits", &err);
	if (err)
		return;
	ext2fs_set_bitmap_padding(test_fs->block_map);
	printf("padded block bitmap: ");
	dump_bitmap(test_fs->block_map, test_fs->super->s_first_data_block,
		    num);
}

void do_set_range_b(int argc, ss_argv_t argv,
		    int sci_idx EXT2FS_ATTR((unused)),
		    void *infop EXT2FS_ATTR((unused)))
{
	unsigned int num, fill, bytes, start, i;
	unsigned char *inbuf, *outbuf;
	int err;
	errcode_t retval, retval2;

	if (check_fs_open(argv[0]))
		return;
	if (argc != 3 && argc != 4) {
		com_err(argv[0], 0, "Usage: set_range_b <num> <byte> [start]");
		exit_status++;
		return;
	}
	num = parse_ulong(argv[1], argv[0], "num", &err);
	if (err)
		return;
	fill = parse_ulong(argv[2], argv[0], "byte", &err) & 0xff;
	if (err)
		return;
	start = test_fs->super->s_first_data_block;
	if (argc == 4) {
		start = parse_ulong(argv[3], argv[0], "start", &err);
		if (err)
			return;
	}
	bytes = (num + 7) / 8;
	inbuf = malloc(bytes ? bytes : 1);
	outbuf = malloc(bytes ? bytes : 1);
	if (!inbuf || !outbuf) {
		free(inbuf);
		free(outbuf);
		exit(1);
	}
	memset(inbuf, (int) fill, bytes);
	/* Poison the output buffer: get_range must initialize all of it */
	memset(outbuf, (int) ~fill, bytes);
	if (argc == 3) {
		/* set_range must also clear the bits which are clear in inbuf */
		ext2fs_clear_block_bitmap(test_fs->block_map);
		if (num > 0)
			ext2fs_mark_block_bitmap_range2(test_fs->block_map,
							start, num);
	}
	retval = ext2fs_set_block_bitmap_range2(test_fs->block_map,
						start, num, inbuf);
	if (retval) {
		retval2 = ext2fs_get_block_bitmap_range2(test_fs->block_map,
							 start, num, outbuf);
		if (retval2 != retval) {
			com_err(argv[0], retval2,
				"get_block_bitmap_range2 mismatch (expected %ld)",
				(long) retval);
			exit_status++;
		}
		printf("set_block_bitmap_range2(%u, %u) returned %s\n",
		       start, num, error_message(retval));
		goto out;
	}
	retval = ext2fs_get_block_bitmap_range2(test_fs->block_map,
						start, num, outbuf);
	if (retval) {
		com_err(argv[0], retval, "get_block_bitmap_range2");
		exit_status++;
		goto out;
	}
	if (memcmp(inbuf, outbuf, bytes) != 0) {
		com_err(argv[0], 0, "range mismatch after set/get!");
		exit_status++;
		goto out;
	}
	for (i = 0; i < num; i++) {
		if (start + i > ext2fs_get_block_bitmap_end2(test_fs->block_map))
			break;
		if (!!ext2fs_test_block_bitmap2(test_fs->block_map,
						start + i) !=
		    !!ext2fs_test_bit(i, inbuf)) {
			com_err(argv[0], 0,
				"bit %u mismatch after set_block_bitmap_range2!",
				start + i);
			exit_status++;
			break;
		}
	}
	if (argc == 3)
		printf("Set/get block bitmap range (%u bits, 0x%02x): OK\n",
		       num, fill);
	else
		printf("Set/get block bitmap range (%u bits at %u, 0x%02x): OK\n",
		       num, start, fill);
out:
	free(inbuf);
	free(outbuf);
}

void do_count_b(int argc, ss_argv_t argv,
		int sci_idx EXT2FS_ATTR((unused)),
		void *infop EXT2FS_ATTR((unused)))
{
	unsigned int start, end;
	int err;
	blk64_t out = 0;
	errcode_t retval;

	if (check_fs_open(argv[0]))
		return;
	if (argc != 3) {
		com_err(argv[0], 0, "Usage: count_b <start> <end>");
		exit_status++;
		return;
	}
	start = parse_ulong(argv[1], argv[0], "start", &err);
	if (err)
		return;
	end = parse_ulong(argv[2], argv[0], "end", &err);
	if (err)
		return;
	retval = ext2fs_count_used_blocks(test_fs, start, end, &out);
	if (retval) {
		printf("count_b(%u, %u) returned %s\n",
		       start, end, error_message(retval));
		return;
	}
	printf("Used blocks in [%u..%u]: %llu\n", start, end,
	       (unsigned long long) out);
}

void do_iter_b(int argc, ss_argv_t argv,
	       int sci_idx EXT2FS_ATTR((unused)),
	       void *infop EXT2FS_ATTR((unused)))
{
	ext2fs_bitmap_iterate iter = NULL;
	blk64_t start = 0, end = 0, blk, prev = 0;
	int err, count = 0;
	errcode_t retval;

	if (check_fs_open(argv[0]))
		return;
	if (argc > 3) {
		com_err(argv[0], 0, "Usage: iter_b [start [end]]");
		exit_status++;
		return;
	}
	if (argc >= 2) {
		start = parse_ulong(argv[1], argv[0], "start", &err);
		if (err)
			return;
	}
	if (argc == 3) {
		end = parse_ulong(argv[2], argv[0], "end", &err);
		if (err)
			return;
	}

	retval = ext2fs_begin_iterate_block_bitmap(test_fs->block_map,
						   start, end, &iter);
	if (retval) {
		printf("iter_b(%llu, %llu) returned %s\n",
		       (unsigned long long) start, (unsigned long long) end,
		       error_message(retval));
		return;
	}

	printf("Blocks:");
	while (ext2fs_iterate_block_bitmap(iter, &blk)) {
		if (!ext2fs_test_block_bitmap2(test_fs->block_map, blk)) {
			com_err(argv[0], 0,
				"*ERROR* yielded clear block %llu!",
				(unsigned long long) blk);
			exit_status++;
		}
		if (count > 0 && blk <= prev) {
			com_err(argv[0], 0,
				"*ERROR* non-increasing block %llu after %llu!",
				(unsigned long long) blk,
				(unsigned long long) prev);
			exit_status++;
		}
		printf(" %llu", (unsigned long long) blk);
		prev = blk;
		count++;
	}
	if (count == 0)
		printf(" (none)");
	printf("\n");

	/* Post-exhaustion call must return 0 and zero *blk */
	blk = 999999;
	if (ext2fs_iterate_block_bitmap(iter, &blk) != 0 || blk != 0) {
		com_err(argv[0], 0,
			"*ERROR* post-exhaustion iter_b returned blk=%llu",
			(unsigned long long) blk);
		exit_status++;
	}
	ext2fs_end_iterate_bitmap(iter);
}

void do_iter_i(int argc, ss_argv_t argv,
	       int sci_idx EXT2FS_ATTR((unused)),
	       void *infop EXT2FS_ATTR((unused)))
{
	ext2fs_bitmap_iterate iter = NULL;
	ext2_ino_t start = 0, end = 0, ino, prev = 0;
	int err, count = 0;
	errcode_t retval;

	if (check_fs_open(argv[0]))
		return;
	if (argc > 3) {
		com_err(argv[0], 0, "Usage: iter_i [start [end]]");
		exit_status++;
		return;
	}
	if (argc >= 2) {
		start = parse_ulong(argv[1], argv[0], "start", &err);
		if (err)
			return;
	}
	if (argc == 3) {
		end = parse_ulong(argv[2], argv[0], "end", &err);
		if (err)
			return;
	}

	retval = ext2fs_begin_iterate_inode_bitmap(test_fs->inode_map,
						   start, end, &iter);
	if (retval) {
		printf("iter_i(%u, %u) returned %s\n",
		       start, end, error_message(retval));
		return;
	}

	printf("Inodes:");
	while (ext2fs_iterate_inode_bitmap(iter, &ino)) {
		if (!ext2fs_test_inode_bitmap2(test_fs->inode_map, ino)) {
			com_err(argv[0], 0,
				"*ERROR* yielded clear inode %u!", ino);
			exit_status++;
		}
		if (count > 0 && ino <= prev) {
			com_err(argv[0], 0,
				"*ERROR* non-increasing inode %u after %u!",
				ino, prev);
			exit_status++;
		}
		printf(" %u", ino);
		prev = ino;
		count++;
	}
	if (count == 0)
		printf(" (none)");
	printf("\n");

	ino = 999999;
	if (ext2fs_iterate_inode_bitmap(iter, &ino) != 0 || ino != 0) {
		com_err(argv[0], 0,
			"*ERROR* post-exhaustion iter_i returned ino=%u", ino);
		exit_status++;
	}
	ext2fs_end_iterate_bitmap(iter);
}

void do_iter_g(int argc, ss_argv_t argv,
	       int sci_idx EXT2FS_ATTR((unused)),
	       void *infop EXT2FS_ATTR((unused)))
{
	ext2fs_generic_bitmap bmap;
	ext2fs_bitmap_iterate iter = NULL;
	__u64 start = 0, end = 0, val, prev = 0;
	int err, count = 0;
	errcode_t retval;

	if (check_fs_open(argv[0]))
		return;
	if (argc < 2 || argc > 4) {
		com_err(argv[0], 0, "Usage: iter_g <block|inode> [start [end]]");
		exit_status++;
		return;
	}
	if (strcmp(argv[1], "block") == 0)
		bmap = test_fs->block_map;
	else if (strcmp(argv[1], "inode") == 0)
		bmap = test_fs->inode_map;
	else {
		com_err(argv[0], 0, "Bad bitmap kind - %s", argv[1]);
		exit_status++;
		return;
	}
	if (argc >= 3) {
		start = parse_ulong(argv[2], argv[0], "start", &err);
		if (err)
			return;
	}
	if (argc == 4) {
		end = parse_ulong(argv[3], argv[0], "end", &err);
		if (err)
			return;
	}

	retval = ext2fs_begin_iterate_generic_bitmap(bmap, start, end, &iter);
	if (retval) {
		printf("iter_g(%s, %llu, %llu) returned %s\n",
		       argv[1], (unsigned long long) start,
		       (unsigned long long) end, error_message(retval));
		return;
	}

	printf("Generic(%s):", argv[1]);
	while (ext2fs_iterate_generic_bitmap(iter, &val)) {
		if (!ext2fs_test_generic_bmap(bmap, val)) {
			com_err(argv[0], 0,
				"*ERROR* yielded clear bit %llu!",
				(unsigned long long) val);
			exit_status++;
		}
		if (count > 0 && val <= prev) {
			com_err(argv[0], 0,
				"*ERROR* non-increasing bit %llu after %llu!",
				(unsigned long long) val,
				(unsigned long long) prev);
			exit_status++;
		}
		printf(" %llu", (unsigned long long) val);
		prev = val;
		count++;
	}
	if (count == 0)
		printf(" (none)");
	printf("\n");

	val = 999999;
	if (ext2fs_iterate_generic_bitmap(iter, &val) != 0 || val != 0) {
		com_err(argv[0], 0,
			"*ERROR* post-exhaustion iter_g returned val=%llu",
			(unsigned long long) val);
		exit_status++;
	}
	ext2fs_end_iterate_bitmap(iter);
}

static int check_iter_seq_blk(const char *label, ext2fs_block_bitmap bmap,
			      blk64_t start, blk64_t end,
			      const blk64_t *expected, size_t nexp)
{
	ext2fs_bitmap_iterate iter = NULL;
	blk64_t blk;
	size_t idx = 0;
	errcode_t retval;

	retval = ext2fs_begin_iterate_block_bitmap(bmap, start, end, &iter);
	if (retval) {
		fprintf(stderr, "FAIL: %s: begin_iterate returned %s\n",
			label, error_message(retval));
		return 1;
	}
	while (ext2fs_iterate_block_bitmap(iter, &blk)) {
		if (idx >= nexp || blk != expected[idx]) {
			fprintf(stderr,
				"FAIL: %s: idx %zu got %llu expected %llu\n",
				label, idx, (unsigned long long) blk,
				idx < nexp ? (unsigned long long) expected[idx] :
				0ULL);
			ext2fs_end_iterate_bitmap(iter);
			return 1;
		}
		idx++;
	}
	if (idx != nexp) {
		fprintf(stderr, "FAIL: %s: got %zu items, expected %zu\n",
			label, idx, nexp);
		ext2fs_end_iterate_bitmap(iter);
		return 1;
	}
	blk = 12345;
	if (ext2fs_iterate_block_bitmap(iter, &blk) != 0 || blk != 0) {
		fprintf(stderr, "FAIL: %s: post-exhaustion not zeroed\n",
			label);
		ext2fs_end_iterate_bitmap(iter);
		return 1;
	}
	ext2fs_end_iterate_bitmap(iter);
	return 0;
}

static int test_iter_bigalloc(unsigned int type)
{
	struct ext2_super_block param;
	ext2_filsys fs = NULL;
	ext2fs_block_bitmap submap = NULL;
	ext2fs_bitmap_iterate iter = NULL;
	static const blk64_t exp_all[] = { 0, 4, 16, 20, 252 };
	static const blk64_t exp_subrange[] = { 4, 16, 20 };
	static const blk64_t exp_head[] = { 0 };
	static const blk64_t exp_tail[] = { 20, 252 };
	static const blk64_t exp_sub_all[] = { 1, 5, 16, 19, 255 };
	static const blk64_t exp_sub_range[] = { 5, 16, 19 };
	errcode_t retval;
	int fails = 0;

	memset(&param, 0, sizeof(param));
	ext2fs_blocks_count_set(&param, 256);
	param.s_inodes_count = 32;
	param.s_rev_level = EXT2_DYNAMIC_REV;
	param.s_log_block_size = 0;
	param.s_log_cluster_size = 2; /* 4 blocks per cluster */
	ext2fs_set_feature_bigalloc(&param);

	retval = ext2fs_initialize("bigalloc iter", EXT2_FLAG_64BITS,
				   &param, test_io_manager, &fs);
	if (retval) {
		com_err("iter_bigalloc", retval, "ext2fs_initialize");
		return 1;
	}
	fs->default_bitmap_type = type;
	ext2fs_free_block_bitmap(fs->block_map);
	fs->block_map = NULL;
	retval = ext2fs_allocate_block_bitmap(fs, "cluster iter",
					      &fs->block_map);
	if (retval) {
		com_err("iter_bigalloc", retval, "allocate_block_bitmap");
		ext2fs_close_free(&fs);
		return 1;
	}

	/* Mark clusters 0, 1, 4, 5, 63 using varied in-cluster block offsets */
	ext2fs_mark_block_bitmap2(fs->block_map, 1);
	ext2fs_mark_block_bitmap2(fs->block_map, 5);
	ext2fs_mark_block_bitmap2(fs->block_map, 16);
	ext2fs_mark_block_bitmap2(fs->block_map, 22);
	ext2fs_mark_block_bitmap2(fs->block_map, 255);

	fails += check_iter_seq_blk("bigalloc all", fs->block_map, 0, 0,
				    exp_all, ARRAY_SIZE(exp_all));
	fails += check_iter_seq_blk("bigalloc [5..21]", fs->block_map, 5, 21,
				    exp_subrange, ARRAY_SIZE(exp_subrange));
	fails += check_iter_seq_blk("bigalloc [0..3]", fs->block_map, 0, 3,
				    exp_head, ARRAY_SIZE(exp_head));
	fails += check_iter_seq_blk("bigalloc [20..0]", fs->block_map, 20, 0,
				    exp_tail, ARRAY_SIZE(exp_tail));

	/* Invalid bigalloc ranges */
	if (ext2fs_begin_iterate_block_bitmap(fs->block_map, 10, 5, &iter) !=
	    EINVAL) {
		fprintf(stderr, "FAIL: bigalloc start>end type %u\n", type);
		fails++;
	}
	if (ext2fs_begin_iterate_block_bitmap(fs->block_map, 3, 2, &iter) !=
	    EINVAL) {
		fprintf(stderr, "FAIL: bigalloc same-cluster start>end %u\n",
			type);
		fails++;
	}
	if (ext2fs_begin_iterate_block_bitmap(fs->block_map, 0, 256, &iter) !=
	    EINVAL) {
		fprintf(stderr, "FAIL: bigalloc end>max type %u\n", type);
		fails++;
	}

	/* Subcluster bitmap (cluster_bits == 0) yields individual blocks */
	retval = ext2fs_allocate_subcluster_bitmap(fs, "subcluster iter",
						   &submap);
	if (retval) {
		com_err("iter_bigalloc", retval, "allocate_subcluster_bitmap");
		ext2fs_close_free(&fs);
		return fails + 1;
	}
	ext2fs_mark_block_bitmap2(submap, 1);
	ext2fs_mark_block_bitmap2(submap, 5);
	ext2fs_mark_block_bitmap2(submap, 16);
	ext2fs_mark_block_bitmap2(submap, 19);
	ext2fs_mark_block_bitmap2(submap, 255);

	fails += check_iter_seq_blk("subcluster all", submap, 0, 0,
				    exp_sub_all, ARRAY_SIZE(exp_sub_all));
	fails += check_iter_seq_blk("subcluster [5..19]", submap, 5, 19,
				    exp_sub_range, ARRAY_SIZE(exp_sub_range));

	ext2fs_free_block_bitmap(submap);
	ext2fs_close_free(&fs);
	return fails;
}

static int test_iter_mutations_and_concurrent(unsigned int type, int flags)
{
	struct ext2_super_block param;
	ext2_filsys fs = NULL;
	ext2fs_bitmap_iterate it1 = NULL, it2 = NULL;
	blk64_t blk, oend = 0;
	static const blk64_t exp_split[] = { 13, 14, 15, 16, 17, 18, 19 };
	static const blk64_t exp_erase[] = { 20, 21, 22 };
	static const blk64_t exp_prefix[] = { 13, 14, 15 };
	static const blk64_t exp_merge[] = { 11, 12, 13, 14, 15, 16 };
	static const blk64_t exp_repop[] = { 20, 25 };
	static const blk64_t exp_conc1[] = { 2, 3, 4, 10, 12, 15, 30, 50, 51, 52 };
	static const blk64_t exp_conc2[] = { 2, 3, 4, 10, 11, 12, 15, 30, 50, 51, 52 };
	size_t i, i1, i2;
	errcode_t retval;
	int fails = 0;

	memset(&param, 0, sizeof(param));
	ext2fs_blocks_count_set(&param, 128);
	param.s_inodes_count = 32;

	retval = ext2fs_initialize("mut iter", flags, &param,
				   test_io_manager, &fs);
	if (retval) {
		com_err("iter_mut", retval, "ext2fs_initialize");
		return 1;
	}
	fs->default_bitmap_type = type;
	ext2fs_free_block_bitmap(fs->block_map);
	fs->block_map = NULL;
	retval = ext2fs_allocate_block_bitmap(fs, "mut map", &fs->block_map);
	if (retval) {
		com_err("iter_mut", retval, "allocate_block_bitmap");
		ext2fs_close_free(&fs);
		return 1;
	}

	/* Case A: split current extent mid-iteration */
	ext2fs_mark_block_bitmap_range2(fs->block_map, 10, 10);
	retval = ext2fs_begin_iterate_block_bitmap(fs->block_map, 0, 0, &it1);
	if (retval ||
	    !ext2fs_iterate_block_bitmap(it1, &blk) || blk != 10 ||
	    !ext2fs_iterate_block_bitmap(it1, &blk) || blk != 11) {
		fprintf(stderr, "FAIL: mut split setup type %u\n", type);
		fails++;
	}
	ext2fs_unmark_block_bitmap2(fs->block_map, 12);
	for (i = 0; i < ARRAY_SIZE(exp_split); i++) {
		if (!ext2fs_iterate_block_bitmap(it1, &blk) ||
		    blk != exp_split[i]) {
			fprintf(stderr, "FAIL: mut split idx %zu type %u\n",
				i, type);
			fails++;
			break;
		}
	}
	if (ext2fs_iterate_block_bitmap(it1, &blk) != 0) {
		fprintf(stderr, "FAIL: mut split trailing bit type %u\n", type);
		fails++;
	}
	ext2fs_end_iterate_bitmap(it1);
	it1 = NULL;

	/* Case B: erase and free the exact extent cached by iterator */
	ext2fs_clear_block_bitmap(fs->block_map);
	ext2fs_mark_block_bitmap_range2(fs->block_map, 10, 5);
	ext2fs_mark_block_bitmap_range2(fs->block_map, 20, 3);
	retval = ext2fs_begin_iterate_block_bitmap(fs->block_map, 0, 0, &it1);
	if (retval ||
	    !ext2fs_iterate_block_bitmap(it1, &blk) || blk != 10 ||
	    !ext2fs_iterate_block_bitmap(it1, &blk) || blk != 11) {
		fprintf(stderr, "FAIL: mut erase setup type %u\n", type);
		fails++;
	}
	ext2fs_unmark_block_bitmap_range2(fs->block_map, 10, 5);
	for (i = 0; i < ARRAY_SIZE(exp_erase); i++) {
		if (!ext2fs_iterate_block_bitmap(it1, &blk) ||
		    blk != exp_erase[i]) {
			fprintf(stderr, "FAIL: mut erase idx %zu type %u\n",
				i, type);
			fails++;
			break;
		}
	}
	if (ext2fs_iterate_block_bitmap(it1, &blk) != 0)
		fails++;
	ext2fs_end_iterate_bitmap(it1);
	it1 = NULL;

	/* Case C: prefix trim of cached extent (start == ext->start path) */
	ext2fs_clear_block_bitmap(fs->block_map);
	ext2fs_mark_block_bitmap_range2(fs->block_map, 10, 6);
	retval = ext2fs_begin_iterate_block_bitmap(fs->block_map, 0, 0, &it1);
	if (retval || !ext2fs_iterate_block_bitmap(it1, &blk) || blk != 10)
		fails++;
	ext2fs_unmark_block_bitmap2(fs->block_map, 10);
	if (!ext2fs_iterate_block_bitmap(it1, &blk) || blk != 11)
		fails++;
	ext2fs_unmark_block_bitmap2(fs->block_map, 11);
	ext2fs_unmark_block_bitmap2(fs->block_map, 12);
	for (i = 0; i < ARRAY_SIZE(exp_prefix); i++) {
		if (!ext2fs_iterate_block_bitmap(it1, &blk) ||
		    blk != exp_prefix[i]) {
			fprintf(stderr, "FAIL: mut prefix idx %zu type %u\n",
				i, type);
			fails++;
			break;
		}
	}
	if (ext2fs_iterate_block_bitmap(it1, &blk) != 0)
		fails++;
	ext2fs_end_iterate_bitmap(it1);
	it1 = NULL;

	/* Case D: mark earlier bit (not revisited) + merge future extents */
	ext2fs_clear_block_bitmap(fs->block_map);
	ext2fs_mark_block_bitmap_range2(fs->block_map, 10, 3);
	ext2fs_mark_block_bitmap_range2(fs->block_map, 15, 2);
	retval = ext2fs_begin_iterate_block_bitmap(fs->block_map, 0, 0, &it1);
	if (retval || !ext2fs_iterate_block_bitmap(it1, &blk) || blk != 10)
		fails++;
	ext2fs_mark_block_bitmap2(fs->block_map, 5);
	ext2fs_mark_block_bitmap_range2(fs->block_map, 13, 2);
	for (i = 0; i < ARRAY_SIZE(exp_merge); i++) {
		if (!ext2fs_iterate_block_bitmap(it1, &blk) ||
		    blk != exp_merge[i]) {
			fprintf(stderr, "FAIL: mut merge idx %zu type %u\n",
				i, type);
			fails++;
			break;
		}
	}
	if (ext2fs_iterate_block_bitmap(it1, &blk) != 0)
		fails++;
	ext2fs_end_iterate_bitmap(it1);
	it1 = NULL;

	/* Case E: clear entire bitmap mid-iteration, and clear + repopulate */
	ext2fs_clear_block_bitmap(fs->block_map);
	ext2fs_mark_block_bitmap_range2(fs->block_map, 10, 6);
	retval = ext2fs_begin_iterate_block_bitmap(fs->block_map, 0, 0, &it1);
	if (retval || !ext2fs_iterate_block_bitmap(it1, &blk) || blk != 10)
		fails++;
	ext2fs_clear_block_bitmap(fs->block_map);
	if (ext2fs_iterate_block_bitmap(it1, &blk) != 0 || blk != 0) {
		fprintf(stderr, "FAIL: mut clear type %u\n", type);
		fails++;
	}
	ext2fs_end_iterate_bitmap(it1);
	it1 = NULL;

	ext2fs_mark_block_bitmap_range2(fs->block_map, 10, 6);
	retval = ext2fs_begin_iterate_block_bitmap(fs->block_map, 0, 0, &it1);
	if (retval || !ext2fs_iterate_block_bitmap(it1, &blk) || blk != 10)
		fails++;
	ext2fs_clear_block_bitmap(fs->block_map);
	ext2fs_mark_block_bitmap2(fs->block_map, 20);
	ext2fs_mark_block_bitmap2(fs->block_map, 25);
	for (i = 0; i < ARRAY_SIZE(exp_repop); i++) {
		if (!ext2fs_iterate_block_bitmap(it1, &blk) ||
		    blk != exp_repop[i]) {
			fprintf(stderr, "FAIL: mut repop idx %zu type %u\n",
				i, type);
			fails++;
			break;
		}
	}
	if (ext2fs_iterate_block_bitmap(it1, &blk) != 0)
		fails++;
	ext2fs_end_iterate_bitmap(it1);
	it1 = NULL;

	/* Case F: fudge_end shrinking end mid-iteration (both (0,0) and bounded) */
	ext2fs_clear_block_bitmap(fs->block_map);
	ext2fs_mark_block_bitmap2(fs->block_map, 5);
	ext2fs_mark_block_bitmap2(fs->block_map, 10);
	ext2fs_mark_block_bitmap2(fs->block_map, 20);
	ext2fs_mark_block_bitmap2(fs->block_map, 30);
	retval = ext2fs_begin_iterate_block_bitmap(fs->block_map, 0, 0, &it1);
	retval |= ext2fs_begin_iterate_block_bitmap(fs->block_map, 0, 25, &it2);
	if (retval ||
	    !ext2fs_iterate_block_bitmap(it1, &blk) || blk != 5 ||
	    !ext2fs_iterate_block_bitmap(it2, &blk) || blk != 5)
		fails++;
	retval = ext2fs_fudge_block_bitmap_end2(fs->block_map, 15, &oend);
	if (retval ||
	    !ext2fs_iterate_block_bitmap(it1, &blk) || blk != 10 ||
	    ext2fs_iterate_block_bitmap(it1, &blk) != 0 ||
	    !ext2fs_iterate_block_bitmap(it2, &blk) || blk != 10 ||
	    ext2fs_iterate_block_bitmap(it2, &blk) != 0) {
		fprintf(stderr, "FAIL: mut fudge_end type %u\n", type);
		fails++;
	}
	ext2fs_end_iterate_bitmap(it1);
	ext2fs_end_iterate_bitmap(it2);
	it1 = it2 = NULL;
	ext2fs_fudge_block_bitmap_end2(fs->block_map, oend, NULL);

	/* Case G: two simultaneous interleaved iterators with mid-flight mutation */
	ext2fs_clear_block_bitmap(fs->block_map);
	ext2fs_mark_block_bitmap_range2(fs->block_map, 2, 3);
	ext2fs_mark_block_bitmap_range2(fs->block_map, 10, 3);
	ext2fs_mark_block_bitmap2(fs->block_map, 30);
	ext2fs_mark_block_bitmap_range2(fs->block_map, 50, 3);
	retval = ext2fs_begin_iterate_block_bitmap(fs->block_map, 0, 0, &it1);
	retval |= ext2fs_begin_iterate_block_bitmap(fs->block_map, 0, 0, &it2);
	if (retval) {
		fprintf(stderr, "FAIL: concurrent begin type %u\n", type);
		fails++;
	} else {
		i1 = i2 = 0;
		/* Advance it2 past 11 (5 items: 2,3,4,10,11) and it1 to 10 (4 items) */
		for (i = 0; i < 4; i++) {
			if (!ext2fs_iterate_block_bitmap(it1, &blk) ||
			    blk != exp_conc1[i1++])
				fails++;
			if (!ext2fs_iterate_block_bitmap(it2, &blk) ||
			    blk != exp_conc2[i2++])
				fails++;
		}
		if (!ext2fs_iterate_block_bitmap(it2, &blk) ||
		    blk != exp_conc2[i2++])
			fails++;
		/* Mutate between it1 (cur=11) and it2 (cur=12) */
		ext2fs_unmark_block_bitmap2(fs->block_map, 11);
		ext2fs_mark_block_bitmap2(fs->block_map, 15);
		while (i1 < ARRAY_SIZE(exp_conc1) || i2 < ARRAY_SIZE(exp_conc2)) {
			if (i1 < ARRAY_SIZE(exp_conc1)) {
				if (!ext2fs_iterate_block_bitmap(it1, &blk) ||
				    blk != exp_conc1[i1++]) {
					fprintf(stderr,
						"FAIL: conc it1 idx %zu type %u\n",
						i1 - 1, type);
					fails++;
					break;
				}
			}
			if (i2 < ARRAY_SIZE(exp_conc2)) {
				if (!ext2fs_iterate_block_bitmap(it2, &blk) ||
				    blk != exp_conc2[i2++]) {
					fprintf(stderr,
						"FAIL: conc it2 idx %zu type %u\n",
						i2 - 1, type);
					fails++;
					break;
				}
			}
		}
		if (ext2fs_iterate_block_bitmap(it1, &blk) != 0 ||
		    ext2fs_iterate_block_bitmap(it2, &blk) != 0)
			fails++;
	}
	ext2fs_end_iterate_bitmap(it1);
	ext2fs_end_iterate_bitmap(it2);
	it1 = it2 = NULL;

	/* Case H: resize down and resize up mid-iteration */
	ext2fs_clear_block_bitmap(fs->block_map);
	ext2fs_mark_block_bitmap2(fs->block_map, 5);
	ext2fs_mark_block_bitmap2(fs->block_map, 10);
	ext2fs_mark_block_bitmap2(fs->block_map, 50);
	ext2fs_mark_block_bitmap2(fs->block_map, 100);
	retval = ext2fs_begin_iterate_block_bitmap(fs->block_map, 0, 0, &it1);
	if (retval || !ext2fs_iterate_block_bitmap(it1, &blk) || blk != 5)
		fails++;
	retval = ext2fs_resize_block_bitmap2(30, 32, fs->block_map);
	if (retval ||
	    !ext2fs_iterate_block_bitmap(it1, &blk) || blk != 10 ||
	    ext2fs_iterate_block_bitmap(it1, &blk) != 0) {
		fprintf(stderr, "FAIL: mut resize down type %u\n", type);
		fails++;
	}
	ext2fs_end_iterate_bitmap(it1);
	it1 = NULL;

	ext2fs_clear_block_bitmap(fs->block_map);
	ext2fs_mark_block_bitmap2(fs->block_map, 5);
	ext2fs_mark_block_bitmap2(fs->block_map, 20);
	retval = ext2fs_begin_iterate_block_bitmap(fs->block_map, 0, 0, &it1);
	if (retval || !ext2fs_iterate_block_bitmap(it1, &blk) || blk != 5)
		fails++;
	retval = ext2fs_resize_block_bitmap2(160, 160, fs->block_map);
	ext2fs_mark_block_bitmap2(fs->block_map, 150);
	if (retval ||
	    !ext2fs_iterate_block_bitmap(it1, &blk) || blk != 20 ||
	    !ext2fs_iterate_block_bitmap(it1, &blk) || blk != 150 ||
	    ext2fs_iterate_block_bitmap(it1, &blk) != 0) {
		fprintf(stderr, "FAIL: mut resize up type %u\n", type);
		fails++;
	}
	ext2fs_end_iterate_bitmap(it1);
	it1 = NULL;

	ext2fs_close_free(&fs);
	return fails;
}

static int test_iter_errors_and_boundaries(void)
{
	struct ext2_super_block param;
	ext2_filsys fs = NULL, fs32 = NULL;
	ext2fs_generic_bitmap hi_bmap = NULL;
	ext2fs_bitmap_iterate iter = NULL;
	struct ext2fs_struct_generic_bitmap_base bad_bmap;
	struct ext2fs_struct_bitmap_iterate bad_iter;
	blk64_t blk;
	ext2_ino_t ino;
	__u64 val;
	errcode_t retval;
	int fails = 0;

	memset(&param, 0, sizeof(param));
	ext2fs_blocks_count_set(&param, 128);
	param.s_inodes_count = 32;

	retval = ext2fs_initialize("err iter", EXT2_FLAG_64BITS, &param,
				   test_io_manager, &fs);
	if (retval)
		return 1;
	retval = ext2fs_initialize("err iter 32", 0, &param,
				   test_io_manager, &fs32);
	if (retval) {
		ext2fs_close_free(&fs);
		return 1;
	}

	/* NULL pointers */
	if (ext2fs_begin_iterate_generic_bitmap(NULL, 0, 0, &iter) != EINVAL ||
	    ext2fs_begin_iterate_generic_bitmap(fs->block_map, 0, 0, NULL) != EINVAL ||
	    ext2fs_begin_iterate_block_bitmap(NULL, 0, 0, &iter) != EINVAL ||
	    ext2fs_begin_iterate_block_bitmap(fs->block_map, 0, 0, NULL) != EINVAL ||
	    ext2fs_begin_iterate_inode_bitmap(NULL, 0, 0, &iter) != EINVAL ||
	    ext2fs_begin_iterate_inode_bitmap(fs->inode_map, 0, 0, NULL) != EINVAL) {
		fprintf(stderr, "FAIL: NULL begin_iterate checks\n");
		fails++;
	}

	/* Mismatched and invalid bitmap magic */
	memset(&bad_bmap, 0, sizeof(bad_bmap));
	bad_bmap.magic = 0xdeadbeef;
	if (ext2fs_begin_iterate_generic_bitmap(&bad_bmap, 0, 0, &iter) !=
	    EXT2_ET_MAGIC_GENERIC_BITMAP ||
	    ext2fs_begin_iterate_block_bitmap(fs->inode_map, 0, 0, &iter) !=
	    EXT2_ET_MAGIC_BLOCK_BITMAP ||
	    ext2fs_begin_iterate_inode_bitmap(fs->block_map, 0, 0, &iter) !=
	    EXT2_ET_MAGIC_INODE_BITMAP) {
		fprintf(stderr, "FAIL: mismatched bitmap magic checks\n");
		fails++;
	}

	/* Mismatched iterate_* on generic iterator and NULL out pointer */
	ext2fs_mark_inode_bitmap2(fs->inode_map, 5);
	ext2fs_mark_block_bitmap2(fs->block_map, 7);
	if (ext2fs_begin_iterate_generic_bitmap(fs->inode_map, 0, 0, &iter) != 0)
		fails++;
	else {
		blk = 99;
		if (ext2fs_iterate_block_bitmap(iter, &blk) != 0 || blk != 0) {
			fprintf(stderr, "FAIL: block iter on inode bitmap\n");
			fails++;
		}
		if (ext2fs_iterate_generic_bitmap(iter, NULL) != 1 ||
		    ext2fs_iterate_generic_bitmap(iter, NULL) != 0) {
			fprintf(stderr, "FAIL: generic iter NULL out\n");
			fails++;
		}
		ext2fs_end_iterate_bitmap(iter);
		iter = NULL;
	}
	if (ext2fs_begin_iterate_generic_bitmap(fs->block_map, 0, 0, &iter) != 0)
		fails++;
	else {
		ino = 99;
		if (ext2fs_iterate_inode_bitmap(iter, &ino) != 0 || ino != 0) {
			fprintf(stderr, "FAIL: inode iter on block bitmap\n");
			fails++;
		}
		ext2fs_end_iterate_bitmap(iter);
		iter = NULL;
	}

	/* NULL / bad magic iterator handling */
	val = 77; blk = 77; ino = 77;
	if (ext2fs_iterate_generic_bitmap(NULL, &val) != 0 || val != 0 ||
	    ext2fs_iterate_block_bitmap(NULL, &blk) != 0 || blk != 0 ||
	    ext2fs_iterate_inode_bitmap(NULL, &ino) != 0 || ino != 0) {
		fprintf(stderr, "FAIL: NULL iter checks\n");
		fails++;
	}
	memset(&bad_iter, 0, sizeof(bad_iter));
	bad_iter.magic = 0xbadcafe;
	val = 88;
	if (ext2fs_iterate_generic_bitmap(&bad_iter, &val) != 0 || val != 0) {
		fprintf(stderr, "FAIL: bad magic iter check\n");
		fails++;
	}
	ext2fs_end_iterate_bitmap(NULL);
	ext2fs_end_iterate_bitmap(&bad_iter);

	/* Legacy 32-bit bitmap rejects >32-bit start/end */
	if (ext2fs_begin_iterate_generic_bitmap(fs32->block_map,
						1ULL << 33, 0, &iter) != EINVAL ||
	    ext2fs_begin_iterate_generic_bitmap(fs32->block_map,
						0, 1ULL << 33, &iter) != EINVAL) {
		fprintf(stderr, "FAIL: 32-bit overflow range rejection\n");
		fails++;
	}

	/* 64-bit max boundary (~0ULL) on rbtree: must not wrap around */
	retval = ext2fs_alloc_generic_bmap(fs, EXT2_ET_MAGIC_GENERIC_BITMAP64,
					   EXT2FS_BMAP64_RBTREE,
					   ~0ULL - 15, ~0ULL, ~0ULL,
					   "hi64", &hi_bmap);
	if (retval) {
		fprintf(stderr, "FAIL: alloc hi64 rbtree: %s\n",
			error_message(retval));
		fails++;
	} else {
		ext2fs_mark_generic_bmap(hi_bmap, ~0ULL - 15);
		ext2fs_mark_generic_bmap(hi_bmap, ~0ULL - 1);
		ext2fs_mark_generic_bmap(hi_bmap, ~0ULL);
		retval = ext2fs_begin_iterate_generic_bitmap(hi_bmap, 0, 0,
							     &iter);
		if (retval ||
		    !ext2fs_iterate_generic_bitmap(iter, &val) ||
		    val != (~0ULL - 15) ||
		    !ext2fs_iterate_generic_bitmap(iter, &val) ||
		    val != (~0ULL - 1) ||
		    !ext2fs_iterate_generic_bitmap(iter, &val) ||
		    val != ~0ULL ||
		    ext2fs_iterate_generic_bitmap(iter, &val) != 0 ||
		    val != 0) {
			fprintf(stderr, "FAIL: ~0ULL boundary iteration\n");
			fails++;
		}
		ext2fs_end_iterate_bitmap(iter);
		ext2fs_free_generic_bmap(hi_bmap);
	}

	ext2fs_close_free(&fs32);
	ext2fs_close_free(&fs);
	return fails;
}

static int test_iter_zero_start(unsigned int type)
{
	struct ext2_super_block param;
	ext2_filsys fs = NULL;
	static const blk64_t exp_all[] = { 0, 1, 10, 63 };
	static const blk64_t exp_head[] = { 0, 1, 10 };
	static const blk64_t exp_tail[] = { 1, 10, 63 };
	errcode_t retval;
	int fails = 0;

	memset(&param, 0, sizeof(param));
	ext2fs_blocks_count_set(&param, 64);
	param.s_inodes_count = 32;
	param.s_log_block_size = 2; /* 4K blocks -> s_first_data_block == 0 */

	retval = ext2fs_initialize("zero start iter", EXT2_FLAG_64BITS,
				   &param, test_io_manager, &fs);
	if (retval)
		return 1;
	fs->default_bitmap_type = type;
	ext2fs_free_block_bitmap(fs->block_map);
	fs->block_map = NULL;
	retval = ext2fs_allocate_block_bitmap(fs, "zero start", &fs->block_map);
	if (retval) {
		ext2fs_close_free(&fs);
		return 1;
	}
	ext2fs_mark_block_bitmap2(fs->block_map, 0);
	ext2fs_mark_block_bitmap2(fs->block_map, 1);
	ext2fs_mark_block_bitmap2(fs->block_map, 10);
	ext2fs_mark_block_bitmap2(fs->block_map, 63);

	fails += check_iter_seq_blk("start=0 all", fs->block_map, 0, 0,
				    exp_all, ARRAY_SIZE(exp_all));
	fails += check_iter_seq_blk("start=0 [0..10]", fs->block_map, 0, 10,
				    exp_head, ARRAY_SIZE(exp_head));
	fails += check_iter_seq_blk("start=0 [1..0]", fs->block_map, 1, 0,
				    exp_tail, ARRAY_SIZE(exp_tail));

	ext2fs_close_free(&fs);
	return fails;
}

static int run_iterator_tests(void)
{
	int fails = 0;

	fails += test_iter_bigalloc(EXT2FS_BMAP64_BITARRAY);
	fails += test_iter_bigalloc(EXT2FS_BMAP64_RBTREE);
	fails += test_iter_zero_start(EXT2FS_BMAP64_BITARRAY);
	fails += test_iter_zero_start(EXT2FS_BMAP64_RBTREE);
	fails += test_iter_mutations_and_concurrent(EXT2FS_BMAP64_BITARRAY,
						    EXT2_FLAG_64BITS);
	fails += test_iter_mutations_and_concurrent(EXT2FS_BMAP64_RBTREE,
						    EXT2_FLAG_64BITS);
	fails += test_iter_mutations_and_concurrent(EXT2FS_BMAP64_BITARRAY, 0);
	fails += test_iter_errors_and_boundaries();
	printf("tst_bitmaps iterator tests: %s\n", fails ? "FAILED" : "OK");
	return fails ? 1 : 0;
}

static int run_subcluster_tests(void)
{
	static const unsigned int types[] = {
		EXT2FS_BMAP64_BITARRAY,
		EXT2FS_BMAP64_RBTREE,
		EXT2FS_BMAP64_AUTODIR,
	};
	struct ext2_super_block param;
	ext2_filsys fs = NULL;
	ext2fs_block_bitmap submap = NULL;
	blk64_t used_blks = 0, used_clusters = 0;
	errcode_t retval;
	size_t t;
	int fails = 0;

	for (t = 0; t < sizeof(types) / sizeof(types[0]); t++) {
		memset(&param, 0, sizeof(param));
		ext2fs_blocks_count_set(&param, 256);
		param.s_inodes_count = 32;
		param.s_rev_level = EXT2_DYNAMIC_REV;
		param.s_log_block_size = 0;
		param.s_log_cluster_size = 2; /* 4 blocks per cluster */
		ext2fs_set_feature_bigalloc(&param);

		retval = ext2fs_initialize("bigalloc test", EXT2_FLAG_64BITS,
					   &param, test_io_manager, &fs);
		if (retval) {
			com_err("subcluster", retval, "ext2fs_initialize");
			return 1;
		}
		fs->default_bitmap_type = types[t];
		ext2fs_free_block_bitmap(fs->block_map);
		fs->block_map = NULL;
		retval = ext2fs_allocate_block_bitmap(fs, "cluster map",
						      &fs->block_map);
		if (retval || ext2fs_get_bitmap_granularity(fs->block_map) != 2) {
			fprintf(stderr, "FAIL: cluster granularity type %u\n",
				types[t]);
			fails++;
		}

		retval = ext2fs_allocate_subcluster_bitmap(fs, "subcluster map",
							   &submap);
		if (retval || ext2fs_get_bitmap_granularity(submap) != 0) {
			fprintf(stderr, "FAIL: subcluster alloc type %u\n",
				types[t]);
			fails++;
		}

		/* Mark individual blocks in clusters [4..7], [16..19], [40..43] */
		ext2fs_mark_block_bitmap2(submap, 5);
		ext2fs_mark_block_bitmap2(submap, 16);
		ext2fs_mark_block_bitmap2(submap, 19);
		ext2fs_mark_block_bitmap2(submap, 42);
		if (!ext2fs_test_block_bitmap2(submap, 5) ||
		    ext2fs_test_block_bitmap2(submap, 4) ||
		    ext2fs_test_block_bitmap2(submap, 6)) {
			fprintf(stderr, "FAIL: subcluster bit isolation %u\n",
				types[t]);
			fails++;
		}

		retval = ext2fs_convert_subcluster_bitmap(fs, &submap);
		if (retval || ext2fs_get_bitmap_granularity(submap) != 2) {
			fprintf(stderr, "FAIL: convert_subcluster type %u\n",
				types[t]);
			fails++;
		}
		if (!ext2fs_test_block_bitmap2(submap, 4) ||
		    !ext2fs_test_block_bitmap2(submap, 7) ||
		    !ext2fs_test_block_bitmap2(submap, 17) ||
		    !ext2fs_test_block_bitmap2(submap, 40) ||
		    ext2fs_test_block_bitmap2(submap, 8) ||
		    ext2fs_test_block_bitmap2(submap, 20)) {
			fprintf(stderr, "FAIL: converted cluster bits %u\n",
				types[t]);
			fails++;
		}

		ext2fs_free_block_bitmap(fs->block_map);
		fs->block_map = submap;
		submap = NULL;
		if (ext2fs_count_used_blocks(fs, 1, 63, &used_blks) != 0 ||
		    used_blks != 12 ||
		    ext2fs_count_used_clusters(fs, 1, 63, &used_clusters) != 0 ||
		    used_clusters != 3) {
			fprintf(stderr, "FAIL: count_used_clusters(%llu,%llu)\n",
				(unsigned long long) used_blks,
				(unsigned long long) used_clusters);
			fails++;
		}

		/* Legacy and journal_dev error checks */
		fs->flags &= ~EXT2_FLAG_64BITS;
		if (ext2fs_allocate_subcluster_bitmap(fs, "legacy", &submap) !=
		    EXT2_ET_CANT_USE_LEGACY_BITMAPS) {
			fprintf(stderr, "FAIL: expected CANT_USE_LEGACY\n");
			fails++;
		}
		fs->flags |= EXT2_FLAG_64BITS;
		ext2fs_set_feature_journal_dev(fs->super);
		if (ext2fs_allocate_subcluster_bitmap(fs, "jdev", &submap) !=
		    EXT2_ET_EXTERNAL_JOURNAL_NOSUPP) {
			fprintf(stderr, "FAIL: expected JOURNAL_NOSUPP\n");
			fails++;
		}
		ext2fs_clear_feature_journal_dev(fs->super);
		ext2fs_close_free(&fs);
	}
	printf("tst_bitmaps subcluster tests: %s\n", fails ? "FAILED" : "OK");
	fails += run_iterator_tests();
	return fails ? 1 : 0;
}

int main(int argc, char **argv)
{
	unsigned int	blocks = 128;
	unsigned int	inodes = 0;
	unsigned int	first_data_block = 0;
	unsigned int	type = EXT2FS_BMAP64_BITARRAY;
	int		c, err, code;
	char		*request = (char *)NULL;
	char		*cmd_file = 0;
	int		sci_idx;
	int		flags = EXT2_FLAG_64BITS;
	int		subcluster_mode = 0;

	add_error_table(&et_ss_error_table);
	add_error_table(&et_ext2_error_table);
	while ((c = getopt(argc, argv, "b:cd:i:lt:R:f:")) != EOF) {
		switch (c) {
		case 'b':
			blocks = parse_ulong(optarg, argv[0],
					     "number of blocks", &err);
			if (err)
				exit(1);
			break;
		case 'c':
			subcluster_mode = 1;
			break;
		case 'd':
			first_data_block = parse_ulong(optarg, argv[0],
						       "first data block",
						       &err);
			if (err)
				exit(1);
			break;
		case 'i':
			inodes = parse_ulong(optarg, argv[0],
					     "number of blocks", &err);
			if (err)
				exit(1);
			break;
		case 'l':	/* Legacy bitmaps */
			flags = 0;
			break;
		case 't':
			type = parse_ulong(optarg, argv[0],
					   "bitmap backend type", &err);
			if (err)
				exit(1);
			break;
		case 'R':
			request = optarg;
			break;
		case 'f':
			cmd_file = optarg;
			break;
		default:
			com_err(argv[0], 0, "Usage: %s [-R request] "
				"[-f cmd_file]", subsystem_name);
			exit(1);
		}
	}

	if (subcluster_mode)
		exit(run_subcluster_tests());

	saved_type = type;
	saved_flags = flags;
	saved_first_data_block = first_data_block;

	sci_idx = ss_create_invocation(subsystem_name, version,
				       (char *)NULL, &tst_bitmaps_cmds, &code);
	if (code) {
		ss_perror(sci_idx, code, "creating invocation");
		exit(1);
	}

	(void) ss_add_request_table (sci_idx, &ss_std_requests, 1, &code);
	if (code) {
		ss_perror(sci_idx, code, "adding standard requests");
		exit (1);
	}

	printf("%s %s.  Type '?' for a list of commands.\n\n",
	       subsystem_name, version);

	setup_filesystem(argv[0], blocks, inodes, first_data_block,
			 type, flags);

	if (request) {
		code = ss_execute_line(sci_idx, request);
		if (code) {
			ss_perror(sci_idx, code, request);
			exit_status++;
		}
	} else if (cmd_file) {
		exit_status = source_file(cmd_file, sci_idx);
	} else {
		ss_listen(sci_idx);
	}

	exit(exit_status);
}

