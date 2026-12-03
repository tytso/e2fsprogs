/*
 * block.c --- iterate over all blocks in an inode
 *
 * Copyright (C) 1993, 1994, 1995, 1996 Theodore Ts'o.
 *
 * %Begin-Header%
 * This file may be redistributed under the terms of the GNU Library
 * General Public License, version 2.
 * %End-Header%
 */

#include "config.h"
#include <stdio.h>
#include <string.h>
#if HAVE_UNISTD_H
#include <unistd.h>
#endif

#include "ext2_fs.h"
#include "ext2fs.h"

struct block_context {
	ext2_filsys	fs;
	int (*func)(ext2_filsys	fs,
		    blk64_t	*blocknr,
		    e2_blkcnt_t	bcount,
		    blk64_t	ref_blk,
		    int		ref_offset,
		    void	*priv_data);
	e2_blkcnt_t	bcount;
	int		bsize;
	int		flags;
	errcode_t	errcode;
	char	*ind_buf;
	char	*dind_buf;
	char	*tind_buf;
	void	*priv_data;
};

#define check_for_ro_violation_return(ctx, ret)				\
	do {								\
		if (((ctx)->flags & BLOCK_FLAG_READ_ONLY) &&		\
		    ((ret) & BLOCK_CHANGED)) {				\
			(ctx)->errcode = EXT2_ET_RO_BLOCK_ITERATE;	\
			ret |= BLOCK_ABORT | BLOCK_ERROR;		\
			return ret;					\
		}							\
	} while (0)

#define check_for_ro_violation_goto(ctx, ret, label)			\
	do {								\
		if (((ctx)->flags & BLOCK_FLAG_READ_ONLY) &&		\
		    ((ret) & BLOCK_CHANGED)) {				\
			(ctx)->errcode = EXT2_ET_RO_BLOCK_ITERATE;	\
			ret |= BLOCK_ABORT | BLOCK_ERROR;		\
			goto label;					\
		}							\
	} while (0)

static int block_iterate_ind(blk_t *ind_block, blk_t ref_block,
			     int ref_offset, struct block_context *ctx)
{
	int	ret = 0, changed = 0;
	int	i, flags, limit, offset;
	blk_t	*block_nr;
	blk64_t	blk64;

	limit = ctx->fs->blocksize >> 2;
	if (!(ctx->flags & BLOCK_FLAG_DEPTH_TRAVERSE) &&
	    !(ctx->flags & BLOCK_FLAG_DATA_ONLY)) {
		blk64 = *ind_block;
		ret = (*ctx->func)(ctx->fs, &blk64,
				   BLOCK_COUNT_IND, ref_block,
				   ref_offset, ctx->priv_data);
		*ind_block = blk64;
	}
	check_for_ro_violation_return(ctx, ret);
	if (!*ind_block || (ret & BLOCK_ABORT)) {
		ctx->bcount += limit;
		return ret;
	}
	if (*ind_block >= ext2fs_blocks_count(ctx->fs->super) ||
	    *ind_block < ctx->fs->super->s_first_data_block) {
		ctx->errcode = EXT2_ET_BAD_IND_BLOCK;
		ret |= BLOCK_ERROR;
		return ret;
	}
	ctx->errcode = ext2fs_read_ind_block(ctx->fs, *ind_block,
					     ctx->ind_buf);
	if (ctx->errcode) {
		ret |= BLOCK_ERROR;
		return ret;
	}

	block_nr = (blk_t *) ctx->ind_buf;
	offset = 0;
	if (ctx->flags & BLOCK_FLAG_APPEND) {
		for (i = 0; i < limit; i++, ctx->bcount++, block_nr++) {
			blk64 = *block_nr;
			flags = (*ctx->func)(ctx->fs, &blk64, ctx->bcount,
					     *ind_block, offset,
					     ctx->priv_data);
			*block_nr = blk64;
			changed	|= flags;
			if (flags & BLOCK_ABORT) {
				ret |= BLOCK_ABORT;
				break;
			}
			offset += sizeof(blk_t);
		}
	} else {
		for (i = 0; i < limit; i++, ctx->bcount++, block_nr++) {
			if (*block_nr == 0)
				goto skip_sparse;
			blk64 = *block_nr;
			flags = (*ctx->func)(ctx->fs, &blk64, ctx->bcount,
					     *ind_block, offset,
					     ctx->priv_data);
			*block_nr = blk64;
			changed	|= flags;
			if (flags & BLOCK_ABORT) {
				ret |= BLOCK_ABORT;
				break;
			}
		skip_sparse:
			offset += sizeof(blk_t);
		}
	}
	check_for_ro_violation_return(ctx, changed);
	if (changed & BLOCK_CHANGED) {
		ctx->errcode = ext2fs_write_ind_block(ctx->fs, *ind_block,
						      ctx->ind_buf);
		if (ctx->errcode)
			ret |= BLOCK_ERROR | BLOCK_ABORT;
	}
	if ((ctx->flags & BLOCK_FLAG_DEPTH_TRAVERSE) &&
	    !(ctx->flags & BLOCK_FLAG_DATA_ONLY) &&
	    !(ret & BLOCK_ABORT)) {
		blk64 = *ind_block;
		ret |= (*ctx->func)(ctx->fs, &blk64,
				    BLOCK_COUNT_IND, ref_block,
				    ref_offset, ctx->priv_data);
		*ind_block = blk64;
	}
	check_for_ro_violation_return(ctx, ret);
	return ret;
}

static int block_iterate_dind(blk_t *dind_block, blk_t ref_block,
			      int ref_offset, struct block_context *ctx)
{
	int	ret = 0, changed = 0;
	int	i, flags, limit, offset;
	blk_t	*block_nr;
	blk64_t	blk64;

	limit = ctx->fs->blocksize >> 2;
	if (!(ctx->flags & (BLOCK_FLAG_DEPTH_TRAVERSE |
			    BLOCK_FLAG_DATA_ONLY))) {
		blk64 = *dind_block;
		ret = (*ctx->func)(ctx->fs, &blk64,
				   BLOCK_COUNT_DIND, ref_block,
				   ref_offset, ctx->priv_data);
		*dind_block = blk64;
	}
	check_for_ro_violation_return(ctx, ret);
	if (!*dind_block || (ret & BLOCK_ABORT)) {
		ctx->bcount += limit*limit;
		return ret;
	}
	if (*dind_block >= ext2fs_blocks_count(ctx->fs->super) ||
	    *dind_block < ctx->fs->super->s_first_data_block) {
		ctx->errcode = EXT2_ET_BAD_DIND_BLOCK;
		ret |= BLOCK_ERROR;
		return ret;
	}
	ctx->errcode = ext2fs_read_ind_block(ctx->fs, *dind_block,
					     ctx->dind_buf);
	if (ctx->errcode) {
		ret |= BLOCK_ERROR;
		return ret;
	}

	block_nr = (blk_t *) ctx->dind_buf;
	offset = 0;
	if (ctx->flags & BLOCK_FLAG_APPEND) {
		for (i = 0; i < limit; i++, block_nr++) {
			flags = block_iterate_ind(block_nr,
						  *dind_block, offset,
						  ctx);
			changed |= flags;
			if (flags & (BLOCK_ABORT | BLOCK_ERROR)) {
				ret |= flags & (BLOCK_ABORT | BLOCK_ERROR);
				break;
			}
			offset += sizeof(blk_t);
		}
	} else {
		for (i = 0; i < limit; i++, block_nr++) {
			if (*block_nr == 0) {
				ctx->bcount += limit;
				continue;
			}
			flags = block_iterate_ind(block_nr,
						  *dind_block, offset,
						  ctx);
			changed |= flags;
			if (flags & (BLOCK_ABORT | BLOCK_ERROR)) {
				ret |= flags & (BLOCK_ABORT | BLOCK_ERROR);
				break;
			}
			offset += sizeof(blk_t);
		}
	}
	check_for_ro_violation_return(ctx, changed);
	if (changed & BLOCK_CHANGED) {
		ctx->errcode = ext2fs_write_ind_block(ctx->fs, *dind_block,
						      ctx->dind_buf);
		if (ctx->errcode)
			ret |= BLOCK_ERROR | BLOCK_ABORT;
	}
	if ((ctx->flags & BLOCK_FLAG_DEPTH_TRAVERSE) &&
	    !(ctx->flags & BLOCK_FLAG_DATA_ONLY) &&
	    !(ret & BLOCK_ABORT)) {
		blk64 = *dind_block;
		ret |= (*ctx->func)(ctx->fs, &blk64,
				    BLOCK_COUNT_DIND, ref_block,
				    ref_offset, ctx->priv_data);
		*dind_block = blk64;
	}
	check_for_ro_violation_return(ctx, ret);
	return ret;
}

static int block_iterate_tind(blk_t *tind_block, blk_t ref_block,
			      int ref_offset, struct block_context *ctx)
{
	int	ret = 0, changed = 0;
	int	i, flags, limit, offset;
	blk_t	*block_nr;
	blk64_t	blk64;

	limit = ctx->fs->blocksize >> 2;
	if (!(ctx->flags & (BLOCK_FLAG_DEPTH_TRAVERSE |
			    BLOCK_FLAG_DATA_ONLY))) {
		blk64 = *tind_block;
		ret = (*ctx->func)(ctx->fs, &blk64,
				   BLOCK_COUNT_TIND, ref_block,
				   ref_offset, ctx->priv_data);
		*tind_block = blk64;
	}
	check_for_ro_violation_return(ctx, ret);
	if (!*tind_block || (ret & BLOCK_ABORT)) {
		ctx->bcount += ((unsigned long long) limit)*limit*limit;
		return ret;
	}
	if (*tind_block >= ext2fs_blocks_count(ctx->fs->super) ||
	    *tind_block < ctx->fs->super->s_first_data_block) {
		ctx->errcode = EXT2_ET_BAD_TIND_BLOCK;
		ret |= BLOCK_ERROR;
		return ret;
	}
	ctx->errcode = ext2fs_read_ind_block(ctx->fs, *tind_block,
					     ctx->tind_buf);
	if (ctx->errcode) {
		ret |= BLOCK_ERROR;
		return ret;
	}

	block_nr = (blk_t *) ctx->tind_buf;
	offset = 0;
	if (ctx->flags & BLOCK_FLAG_APPEND) {
		for (i = 0; i < limit; i++, block_nr++) {
			flags = block_iterate_dind(block_nr,
						   *tind_block,
						   offset, ctx);
			changed |= flags;
			if (flags & (BLOCK_ABORT | BLOCK_ERROR)) {
				ret |= flags & (BLOCK_ABORT | BLOCK_ERROR);
				break;
			}
			offset += sizeof(blk_t);
		}
	} else {
		for (i = 0; i < limit; i++, block_nr++) {
			if (*block_nr == 0) {
				ctx->bcount += limit*limit;
				continue;
			}
			flags = block_iterate_dind(block_nr,
						   *tind_block,
						   offset, ctx);
			changed |= flags;
			if (flags & (BLOCK_ABORT | BLOCK_ERROR)) {
				ret |= flags & (BLOCK_ABORT | BLOCK_ERROR);
				break;
			}
			offset += sizeof(blk_t);
		}
	}
	check_for_ro_violation_return(ctx, changed);
	if (changed & BLOCK_CHANGED) {
		ctx->errcode = ext2fs_write_ind_block(ctx->fs, *tind_block,
						      ctx->tind_buf);
		if (ctx->errcode)
			ret |= BLOCK_ERROR | BLOCK_ABORT;
	}
	if ((ctx->flags & BLOCK_FLAG_DEPTH_TRAVERSE) &&
	    !(ctx->flags & BLOCK_FLAG_DATA_ONLY) &&
	    !(ret & BLOCK_ABORT)) {
		blk64 = *tind_block;
		ret |= (*ctx->func)(ctx->fs, &blk64,
				    BLOCK_COUNT_TIND, ref_block,
				    ref_offset, ctx->priv_data);
		*tind_block = blk64;
	}
	check_for_ro_violation_return(ctx, ret);
	return ret;
}

struct extent_open_node {
	blk64_t	pblk;
	blk64_t	lblk;
};

struct extent_node_list {
	struct extent_open_node	*nodes;
	int			count;
	int			cap;
};

/*
 * Append an interior extent-tree node (physical block number and starting
 * logical block) to a dynamically grown node list, doubling capacity as
 * needed.
 */
static errcode_t extent_nodes_push(struct extent_node_list *list,
				   blk64_t pblk, blk64_t lblk)
{
	errcode_t	retval;
	int		new_cap;

	if (list->count >= list->cap) {
		new_cap = list->cap ? list->cap * 2 : 8;
		retval = ext2fs_resize_mem(
			(unsigned long) list->cap * sizeof(*list->nodes),
			(unsigned long) new_cap * sizeof(*list->nodes),
			&list->nodes);
		if (retval)
			return retval;
		list->cap = new_cap;
	}
	list->nodes[list->count].pblk = pblk;
	list->nodes[list->count].lblk = lblk;
	list->count++;
	return 0;
}

/*
 * Return 1 if the node list contains an entry with physical block pblk,
 * or 0 otherwise.
 */
static int extent_nodes_contains(const struct extent_node_list *list,
				 blk64_t pblk)
{
	int	i;

	for (i = 0; i < list->count; i++) {
		if (list->nodes[i].pblk == pblk)
			return 1;
	}
	return 0;
}

/*
 * Position handle at the first leaf extent covering a logical block at or
 * after target_lblk (i.e., e_lblk + e_len > target_lblk), either containing
 * target_lblk itself or the next mapped extent after a hole.  Unlike
 * ext2fs_extent_goto(), which returns EXT2_ET_EXTENT_NOT_FOUND on a hole
 * (leaving handle on the preceding extent) and may leave visit_num == 0 on
 * ancestors, this sets *found = 0 only when no mapped extent exists at or
 * after target_lblk and ensures visit_num == 1 on every interior ancestor
 * along the path so that subsequent EXT2_EXTENT_NEXT / EXT2_EXTENT_NEXT_LEAF
 * calls never re-descend into the current subtree.
 */
static errcode_t extent_find_from(ext2_extent_handle_t handle,
				  blk64_t target_lblk,
				  struct ext2fs_extent *out, int *found)
{
	struct ext2fs_extent	ext, next;
	errcode_t		retval;

	*found = 0;
	retval = ext2fs_extent_get(handle, EXT2_EXTENT_ROOT, &ext);
	if (retval == EXT2_ET_EXTENT_NO_NEXT)
		return 0;
	if (retval)
		return retval;

	while (!(ext.e_flags & EXT2_EXTENT_FLAGS_LEAF)) {
		while (1) {
			retval = ext2fs_extent_get(handle, EXT2_EXTENT_NEXT_SIB,
						   &next);
			if (retval == EXT2_ET_EXTENT_NO_NEXT)
				break;
			if (retval)
				return retval;
			if (target_lblk == next.e_lblk) {
				ext = next;
				break;
			}
			if (target_lblk > next.e_lblk) {
				ext = next;
				continue;
			}
			retval = ext2fs_extent_get(handle, EXT2_EXTENT_PREV_SIB,
						   &ext);
			if (retval)
				return retval;
			break;
		}
		/*
		 * EXT2_EXTENT_PREV_SIB already sets visit_num = 1 (reflected
		 * by SECOND_VISIT); otherwise EXT2_EXTENT_NEXT increments
		 * visit_num from 0 to 1 and descends into the child node.
		 */
		retval = ext2fs_extent_get(handle,
			(ext.e_flags & EXT2_EXTENT_FLAGS_SECOND_VISIT) ?
			EXT2_EXTENT_DOWN : EXT2_EXTENT_NEXT, &ext);
		if (retval)
			return retval;
	}

	while (ext.e_lblk + ext.e_len <= target_lblk) {
		retval = ext2fs_extent_get(handle, EXT2_EXTENT_NEXT_LEAF, &ext);
		if (retval == EXT2_ET_EXTENT_NO_NEXT)
			return 0;
		if (retval)
			return retval;
	}

	*out = ext;
	*found = 1;
	return 0;
}

/*
 * Collect the interior ancestors of the current leaf into list in top-down
 * order (index 0 is closest to the root).  Leaves handle at level 0.
 */
static errcode_t extent_collect_ancestors(ext2_extent_handle_t handle,
					  struct extent_node_list *list)
{
	struct ext2fs_extent	node;
	struct extent_open_node	tmp;
	errcode_t		retval;
	int			lo, hi;

	list->count = 0;
	while (1) {
		retval = ext2fs_extent_get(handle, EXT2_EXTENT_UP, &node);
		if (retval == EXT2_ET_EXTENT_NO_UP)
			break;
		if (retval)
			return retval;
		retval = extent_nodes_push(list, node.e_pblk, node.e_lblk);
		if (retval)
			return retval;
	}

	for (lo = 0, hi = list->count - 1; lo < hi; lo++, hi--) {
		tmp = list->nodes[lo];
		list->nodes[lo] = list->nodes[hi];
		list->nodes[hi] = tmp;
	}
	return 0;
}

/*
 * Invoke the iterator callback for an interior/index extent-tree block
 * (blockcnt == -1).  Checks the per-call (r & BLOCK_CHANGED) flag rather than
 * the cumulative *ret mask, enforces BLOCK_FLAG_READ_ONLY, and updates the
 * on-disk index entry via ext2fs_extent_replace() only when this callback
 * modified *blocknr.  Returns non-zero if iteration must stop (error or
 * BLOCK_ABORT).
 */
static int visit_extent_nonleaf(struct block_context *ctx,
				ext2_extent_handle_t handle,
				struct ext2fs_extent *node, int *ret)
{
	blk64_t	blk = node->e_pblk;
	int	r;

	r = (*ctx->func)(ctx->fs, &blk, -1, 0, 0, ctx->priv_data);
	*ret |= r;
	if ((ctx->flags & BLOCK_FLAG_READ_ONLY) && (r & BLOCK_CHANGED)) {
		ctx->errcode = EXT2_ET_RO_BLOCK_ITERATE;
		*ret |= BLOCK_ABORT | BLOCK_ERROR;
		return 1;
	}
	if (r & BLOCK_CHANGED) {
		node->e_pblk = blk;
		ctx->errcode = ext2fs_extent_replace(handle, 0, node);
		if (ctx->errcode)
			return 1;
	}
	return (*ret & BLOCK_ABORT) ? 1 : 0;
}

/*
 * Reconcile post-order (BLOCK_FLAG_DEPTH_TRAVERSE) non-leaf metadata visits
 * after ext2fs_extent_set_bmap() mutated the extent ending at last_lblk.
 *
 * First, emit SECOND_VISIT bottom-up for each surviving node in open_path
 * that is no longer an ancestor of the next extent (skipping nodes that
 * were freed when their last child was deleted).  Second, if a node split
 * allocated new tree block(s) covering last_present_lblk that we are already
 * leaving, emit their SECOND_VISIT bottom-up as well.
 */
static errcode_t extent_resync_postorder(struct block_context *ctx,
					 ext2_extent_handle_t handle,
					 const struct extent_node_list *open_path,
					 const struct extent_node_list *new_path,
					 blk64_t last_lblk, int has_present,
					 blk64_t last_present_lblk, int *ret)
{
	struct ext2fs_extent	tmp, node;
	errcode_t		retval;
	int			found, k, h;

	/*
	 * Emit post-order SECOND_VISIT bottom-up for surviving open_path
	 * ancestors that are no longer ancestors of the next extent.
	 */
	for (k = open_path->count - 1; k >= 0; k--) {
		blk64_t cand_pblk = open_path->nodes[k].pblk;
		blk64_t cand_lblk = open_path->nodes[k].lblk;

		if (extent_nodes_contains(new_path, cand_pblk))
			continue;
		retval = extent_find_from(handle, cand_lblk, &tmp, &found);
		if (retval)
			return retval;
		if (!found || tmp.e_lblk > last_lblk)
			continue;
		while (1) {
			retval = ext2fs_extent_get(handle, EXT2_EXTENT_UP,
						   &node);
			if (retval == EXT2_ET_EXTENT_NO_UP)
				break;
			if (retval)
				return retval;
			if (node.e_pblk == cand_pblk) {
				if (visit_extent_nonleaf(ctx, handle, &node,
							 ret))
					return ctx->errcode;
				break;
			}
		}
	}

	/*
	 * If a split allocated new tree block(s) during this extent and we
	 * are already leaving them, emit their post-order SECOND_VISIT
	 * bottom-up.  Newly split nodes at height h either exceed the prior
	 * depth (root split) or have e_lblk > open_path[old_depth - 1 - h],
	 * distinguishing them from already-closed left-sibling nodes that
	 * absorbed a merged extent.
	 */
	if (has_present) {
		retval = extent_find_from(handle, last_present_lblk, &tmp,
					  &found);
		if (retval)
			return retval;
		if (found && tmp.e_lblk <= last_lblk) {
			h = 0;
			while (1) {
				retval = ext2fs_extent_get(handle,
							   EXT2_EXTENT_UP,
							   &node);
				if (retval == EXT2_ET_EXTENT_NO_UP)
					break;
				if (retval)
					return retval;
				if (!extent_nodes_contains(open_path,
							   node.e_pblk) &&
				    !extent_nodes_contains(new_path,
							   node.e_pblk) &&
				    (h >= open_path->count ||
				     node.e_lblk >
				     open_path->nodes[open_path->count - 1 - h].lblk)) {
					if (visit_extent_nonleaf(ctx, handle,
								 &node, ret))
						return ctx->errcode;
				}
				h++;
			}
		}
	}

	return 0;
}

/*
 * Reconcile pre-order (non-DEPTH_TRAVERSE) non-leaf metadata visits after
 * ext2fs_extent_set_bmap() mutated the current extent.  For each ancestor
 * in new_path (top-down) of the next extent at next_lblk that was not
 * already open in open_path, position the handle on that ancestor, invoke
 * the callback, and record any updated physical block number in new_path.
 */
static errcode_t extent_resync_preorder(struct block_context *ctx,
					ext2_extent_handle_t handle,
					const struct extent_node_list *open_path,
					struct extent_node_list *new_path,
					blk64_t next_lblk, int *ret)
{
	struct ext2fs_extent	tmp, node;
	errcode_t		retval;
	int			found, k, steps, s;

	for (k = 0; k < new_path->count; k++) {
		if (extent_nodes_contains(open_path, new_path->nodes[k].pblk))
			continue;
		retval = extent_find_from(handle, next_lblk, &tmp, &found);
		if (retval)
			return retval;
		if (!found)
			break;
		steps = new_path->count - k;
		for (s = 0; s < steps; s++) {
			retval = ext2fs_extent_get(handle, EXT2_EXTENT_UP,
						   &node);
			if (retval)
				return retval;
		}
		if (visit_extent_nonleaf(ctx, handle, &node, ret))
			return ctx->errcode;
		new_path->nodes[k].pblk = node.e_pblk;
	}
	return 0;
}

errcode_t ext2fs_block_iterate3(ext2_filsys fs,
				ext2_ino_t ino,
				int	flags,
				char *block_buf,
				int (*func)(ext2_filsys fs,
					    blk64_t	*blocknr,
					    e2_blkcnt_t	blockcnt,
					    blk64_t	ref_blk,
					    int		ref_offset,
					    void	*priv_data),
				void *priv_data)
{
	int	i;
	int	r, ret = 0;
	struct ext2_inode inode;
	errcode_t	retval;
	struct block_context ctx;
	int	limit;
	blk64_t	blk64;

	EXT2_CHECK_MAGIC(fs, EXT2_ET_MAGIC_EXT2FS_FILSYS);

	ctx.errcode = ext2fs_read_inode(fs, ino, &inode);
	if (ctx.errcode)
		return ctx.errcode;

	/*
	 * An inode with inline data has no blocks over which to
	 * iterate, so return an error code indicating this fact.
	 */
	if (inode.i_flags & EXT4_INLINE_DATA_FL)
		return EXT2_ET_INLINE_DATA_CANT_ITERATE;

	/*
	 * Check to see if we need to limit large files
	 */
	if (flags & BLOCK_FLAG_NO_LARGE) {
		if (!LINUX_S_ISDIR(inode.i_mode) &&
		    (inode.i_size_high != 0))
			return EXT2_ET_FILE_TOO_BIG;
	}

	limit = fs->blocksize >> 2;

	ctx.fs = fs;
	ctx.func = func;
	ctx.priv_data = priv_data;
	ctx.flags = flags;
	ctx.bcount = 0;
	if (block_buf) {
		ctx.ind_buf = block_buf;
	} else {
		retval = ext2fs_get_array(3, fs->blocksize, &ctx.ind_buf);
		if (retval)
			return retval;
	}
	ctx.dind_buf = ctx.ind_buf + fs->blocksize;
	ctx.tind_buf = ctx.dind_buf + fs->blocksize;

	/*
	 * Iterate over the HURD translator block (if present)
	 */
	if ((fs->super->s_creator_os == EXT2_OS_HURD) &&
	    !(flags & BLOCK_FLAG_DATA_ONLY)) {
		if (inode.osd1.hurd1.h_i_translator) {
			blk64 = inode.osd1.hurd1.h_i_translator;
			ret |= (*ctx.func)(fs, &blk64,
					   BLOCK_COUNT_TRANSLATOR,
					   0, 0, priv_data);
			inode.osd1.hurd1.h_i_translator = (blk_t) blk64;
			if (ret & BLOCK_ABORT)
				goto abort_exit;
			check_for_ro_violation_goto(&ctx, ret, abort_exit);
		}
	}

	if (inode.i_flags & EXT4_EXTENTS_FL) {
		ext2_extent_handle_t	handle;
		struct ext2fs_extent	extent;
		struct extent_node_list	open_path = { NULL, 0, 0 };
		struct extent_node_list	new_path = { NULL, 0, 0 };
		e2_blkcnt_t		blockcnt = 0;
		blk64_t			blk, new_blk;
		int			op = EXT2_EXTENT_ROOT;
		int			uninit;
		unsigned int		j;

		ctx.errcode = ext2fs_extent_open2(fs, ino, &inode, &handle);
		if (ctx.errcode)
			goto abort_exit;

		while (1) {
			if (op == EXT2_EXTENT_CURRENT)
				ctx.errcode = 0;
			else
				ctx.errcode = ext2fs_extent_get(handle, op,
								&extent);
			if (ctx.errcode) {
				if (ctx.errcode != EXT2_ET_EXTENT_NO_NEXT)
					break;
				ctx.errcode = 0;
				if (!(flags & BLOCK_FLAG_APPEND))
					break;
			next_block_set:
				blk = 0;
				r = (*ctx.func)(fs, &blk, blockcnt,
						0, 0, priv_data);
				ret |= r;
				check_for_ro_violation_goto(&ctx, ret,
							    extent_done);
				if (r & BLOCK_CHANGED) {
					ctx.errcode =
						ext2fs_extent_set_bmap(handle,
						       (blk64_t) blockcnt++,
						       (blk64_t) blk, 0);
					if (ctx.errcode || (ret & BLOCK_ABORT))
						break;
					if (blk)
						goto next_block_set;
				}
				break;
			}

			op = EXT2_EXTENT_NEXT;
			blk = extent.e_pblk;
			if (!(extent.e_flags & EXT2_EXTENT_FLAGS_LEAF)) {
				if (ctx.flags & BLOCK_FLAG_DATA_ONLY)
					continue;
				if (!(extent.e_flags &
				      EXT2_EXTENT_FLAGS_SECOND_VISIT)) {
					if (!(ctx.flags &
					      BLOCK_FLAG_DEPTH_TRAVERSE)) {
						if (visit_extent_nonleaf(&ctx,
								handle, &extent,
								&ret))
							goto extent_done;
					}
					ctx.errcode = extent_nodes_push(
						&open_path, extent.e_pblk,
						extent.e_lblk);
					if (ctx.errcode)
						goto extent_done;
				} else {
					if (ctx.flags &
					    BLOCK_FLAG_DEPTH_TRAVERSE) {
						if (visit_extent_nonleaf(&ctx,
								handle, &extent,
								&ret))
							goto extent_done;
					}
					if (open_path.count > 0)
						open_path.count--;
				}
				continue;
			}
			uninit = 0;
			if (extent.e_flags & EXT2_EXTENT_FLAGS_UNINIT)
				uninit = EXT2_EXTENT_SET_BMAP_UNINIT;

#if 0
			printf("lblk %llu pblk %llu len %d blockcnt %llu\n",
			       extent.e_lblk, extent.e_pblk,
			       extent.e_len, blockcnt);
#endif
			if (extent.e_lblk + extent.e_len <= (blk64_t) blockcnt)
				continue;
			if (extent.e_lblk > (blk64_t) blockcnt)
				blockcnt = extent.e_lblk;
			j = blockcnt - extent.e_lblk;
			blk += j;
			{
				blk64_t	last_lblk = extent.e_lblk +
						    extent.e_len - 1;
				blk64_t	last_present_lblk = 0;
				int	has_present = 0;
				int	extent_changed = 0;

				for (; j < extent.e_len;
				     blk++, blockcnt++, j++) {
					new_blk = blk;
					r = (*ctx.func)(fs, &new_blk, blockcnt,
							0, 0, priv_data);
					ret |= r;
					check_for_ro_violation_goto(&ctx, ret,
								    extent_done);
					if (r & BLOCK_CHANGED) {
						extent_changed = 1;
						ctx.errcode =
							ext2fs_extent_set_bmap(
								handle,
								(blk64_t) blockcnt,
								new_blk, uninit);
						if (ctx.errcode)
							goto extent_done;
					}
					if (new_blk) {
						has_present = 1;
						last_present_lblk =
							(blk64_t) blockcnt;
					}
					if (ret & BLOCK_ABORT)
						goto extent_done;
				}

				if (extent_changed) {
					struct ext2fs_extent	next_ext;
					struct extent_node_list	tmp_list;
					int			has_next = 0;

					new_path.count = 0;
					if (last_lblk < EXT_MAX_EXTENT_LBLK) {
						ctx.errcode = extent_find_from(
							handle, last_lblk + 1,
							&next_ext, &has_next);
						if (ctx.errcode)
							goto extent_done;
					}
					if (has_next &&
					    !(ctx.flags & BLOCK_FLAG_DATA_ONLY)) {
						ctx.errcode =
							extent_collect_ancestors(
								handle,
								&new_path);
						if (ctx.errcode)
							goto extent_done;
					}

					if (!(ctx.flags & BLOCK_FLAG_DATA_ONLY)) {
						if (ctx.flags &
						    BLOCK_FLAG_DEPTH_TRAVERSE) {
							ctx.errcode =
								extent_resync_postorder(
									&ctx,
									handle,
									&open_path,
									&new_path,
									last_lblk,
									has_present,
									last_present_lblk,
									&ret);
							if (ctx.errcode ||
							    (ret & BLOCK_ABORT))
								goto extent_done;
						} else if (has_next) {
							ctx.errcode =
								extent_resync_preorder(
									&ctx,
									handle,
									&open_path,
									&new_path,
									next_ext.e_lblk,
									&ret);
							if (ctx.errcode ||
							    (ret & BLOCK_ABORT))
								goto extent_done;
						}
					}

					tmp_list = open_path;
					open_path = new_path;
					new_path = tmp_list;

					if (!has_next) {
						if (flags & BLOCK_FLAG_APPEND)
							goto next_block_set;
						break;
					}

					ctx.errcode = extent_find_from(
						handle, next_ext.e_lblk,
						&extent, &has_next);
					if (ctx.errcode)
						goto extent_done;
					if (!has_next) {
						if (flags & BLOCK_FLAG_APPEND)
							goto next_block_set;
						break;
					}
					op = EXT2_EXTENT_CURRENT;
				}
			}
		}

	extent_done:
		ext2fs_free_mem(&open_path.nodes);
		ext2fs_free_mem(&new_path.nodes);
		ext2fs_extent_free(handle);
		ret |= BLOCK_ERROR; /* ctx.errcode is always valid here */
		goto errout;
	}

	/*
	 * Iterate over normal data blocks
	 */
	for (i = 0; i < EXT2_NDIR_BLOCKS ; i++, ctx.bcount++) {
		if (inode.i_block[i] || (flags & BLOCK_FLAG_APPEND)) {
			blk64 = inode.i_block[i];
			ret |= (*ctx.func)(fs, &blk64, ctx.bcount, 0, i, 
					   priv_data);
			inode.i_block[i] = (blk_t) blk64;
			if (ret & BLOCK_ABORT)
				goto abort_exit;
		}
	}
	check_for_ro_violation_goto(&ctx, ret, abort_exit);
	if (inode.i_block[EXT2_IND_BLOCK] || (flags & BLOCK_FLAG_APPEND)) {
		ret |= block_iterate_ind(&inode.i_block[EXT2_IND_BLOCK], 
					 0, EXT2_IND_BLOCK, &ctx);
		if (ret & BLOCK_ABORT)
			goto abort_exit;
	} else
		ctx.bcount += limit;
	if (inode.i_block[EXT2_DIND_BLOCK] || (flags & BLOCK_FLAG_APPEND)) {
		ret |= block_iterate_dind(&inode.i_block[EXT2_DIND_BLOCK],
					  0, EXT2_DIND_BLOCK, &ctx);
		if (ret & BLOCK_ABORT)
			goto abort_exit;
	} else
		ctx.bcount += limit * limit;
	if (inode.i_block[EXT2_TIND_BLOCK] || (flags & BLOCK_FLAG_APPEND)) {
		ret |= block_iterate_tind(&inode.i_block[EXT2_TIND_BLOCK],
					  0, EXT2_TIND_BLOCK, &ctx);
		if (ret & BLOCK_ABORT)
			goto abort_exit;
	}

abort_exit:
	if (ret & BLOCK_CHANGED) {
		retval = ext2fs_write_inode(fs, ino, &inode);
		if (retval) {
			ret |= BLOCK_ERROR;
			ctx.errcode = retval;
		}
	}
errout:
	if (!block_buf)
		ext2fs_free_mem(&ctx.ind_buf);

	return (ret & BLOCK_ERROR) ? ctx.errcode : 0;
}

/*
 * Emulate the old ext2fs_block_iterate function!
 */

struct xlate64 {
	int (*func)(ext2_filsys fs,
		    blk_t	*blocknr,
		    e2_blkcnt_t	blockcnt,
		    blk_t	ref_blk,
		    int		ref_offset,
		    void	*priv_data);
	void *real_private;
};

static int xlate64_func(ext2_filsys fs, blk64_t	*blocknr,
			e2_blkcnt_t blockcnt, blk64_t ref_blk,
			int ref_offset, void *priv_data)
{
	struct xlate64 *xl = (struct xlate64 *) priv_data;
	int		ret;
	blk_t		block32 = *blocknr;
	
	ret = (*xl->func)(fs, &block32, blockcnt, (blk_t) ref_blk, ref_offset,
			     xl->real_private);
	*blocknr = block32;
	return ret;
}

errcode_t ext2fs_block_iterate2(ext2_filsys fs,
				ext2_ino_t ino,
				int	flags,
				char *block_buf,
				int (*func)(ext2_filsys fs,
					    blk_t	*blocknr,
					    e2_blkcnt_t	blockcnt,
					    blk_t	ref_blk,
					    int		ref_offset,
					    void	*priv_data),
				void *priv_data)
{
	struct xlate64 xl;

	xl.real_private = priv_data;
	xl.func = func;

	return ext2fs_block_iterate3(fs, ino, flags, block_buf, 
				     xlate64_func, &xl);
}


struct xlate {
	int (*func)(ext2_filsys	fs,
		    blk_t	*blocknr,
		    int		bcount,
		    void	*priv_data);
	void *real_private;
};

#ifdef __TURBOC__
 #pragma argsused
#endif
static int xlate_func(ext2_filsys fs, blk_t *blocknr, e2_blkcnt_t blockcnt,
		      blk_t ref_block EXT2FS_ATTR((unused)),
		      int ref_offset EXT2FS_ATTR((unused)),
		      void *priv_data)
{
	struct xlate *xl = (struct xlate *) priv_data;

	return (*xl->func)(fs, blocknr, (int) blockcnt, xl->real_private);
}

errcode_t ext2fs_block_iterate(ext2_filsys fs,
			       ext2_ino_t ino,
			       int	flags,
			       char *block_buf,
			       int (*func)(ext2_filsys fs,
					   blk_t	*blocknr,
					   int	blockcnt,
					   void	*priv_data),
			       void *priv_data)
{
	struct xlate xl;

	xl.real_private = priv_data;
	xl.func = func;

	return ext2fs_block_iterate2(fs, ino, BLOCK_FLAG_NO_LARGE | flags,
				     block_buf, xlate_func, &xl);
}

