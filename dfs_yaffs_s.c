#include <rtthread.h>
#include <dfs_fs.h>
#include <dfs_file.h>

#include "yaffs/yaffs_guts.h"
#include "yaffs/direct/yaffsfs.h"
#include "yaffs/direct/yaffs_flashif.h"

#if (RT_VER_NUM >= 0x50000)
typedef struct dfs_file yaffs_dfs_fd_t;
typedef ssize_t yaffs_rw_ret_t;
typedef off_t yaffs_off_t;
#define YAFFS_FILE_FS(f)       ((f)->vnode->fs)
#define YAFFS_FILE_PATH(f)     ((f)->vnode->path)
#define YAFFS_FILE_SIZE(f)     ((f)->vnode->size)
#else
typedef struct dfs_fd yaffs_dfs_fd_t;
typedef int yaffs_rw_ret_t;
typedef rt_off_t yaffs_off_t;
#define YAFFS_FILE_FS(f)       ((struct dfs_filesystem *)((f)->data))
#define YAFFS_FILE_PATH(f)     ((f)->path)
#define YAFFS_FILE_SIZE(f)     ((f)->size)
#endif

static const char *yaffs_rel_path(const char *path)
{
    while (*path == '/')
    {
        path++;
    }
    return (*path == '\0') ? "." : path;
}

static int dfs_yfile_open(yaffs_dfs_fd_t *file)
{
    struct dfs_filesystem *fs;
    struct yaffs_obj *obj;
    const char *rel_path;
    int fd;
    int oflag;
    int result;

    fs = YAFFS_FILE_FS(file);
    obj = (struct yaffs_obj *)fs->data;
    rel_path = yaffs_rel_path(YAFFS_FILE_PATH(file));

    oflag = file->flags;
    if (oflag & O_DIRECTORY)
    {
        yaffs_DIR *dir;
        if (oflag & O_CREAT)
        {
            result = yaffs_mkdir_reldir(obj, rel_path, 0x777);
            if (result < 0)
                return yaffsfs_GetLastError();
        }
        /* open dir */
        dir = yaffs_opendir_reldir(obj, rel_path);
        if (dir == RT_NULL)
            return yaffsfs_GetLastError();
        /* save this pointer, will be used by dfs_yfile_getdents */
        file->data = dir;
        return 0;
    }

    /* regular file operations */
    fd = yaffs_open_reldir(obj, rel_path, oflag, S_IREAD | S_IWRITE);
    if (fd < 0)
        return yaffsfs_GetLastError();

    file->data = (void *)(rt_base_t)(fd + 1);
    file->pos = yaffs_lseek(fd, 0, SEEK_CUR);
    YAFFS_FILE_SIZE(file) = yaffs_lseek(fd, 0, SEEK_END);
    yaffs_lseek(fd, file->pos, SEEK_SET);

    if (oflag & O_APPEND)
    {
        file->pos = YAFFS_FILE_SIZE(file);
        YAFFS_FILE_SIZE(file) = yaffs_lseek(fd, 0, SEEK_END);
    }

    return 0;
}

static int dfs_yfile_close(yaffs_dfs_fd_t *file)
{
    int oflag;
    int fd;

    oflag = file->flags;
    if (oflag & O_DIRECTORY)
    {
        if (yaffs_closedir((yaffs_DIR *)(file->data)) < 0)
            return yaffsfs_GetLastError();
        return 0;
    }

    fd = (int)((rt_base_t)file->data) - 1;
    if (yaffs_close(fd) == 0)
        return 0;

    return yaffsfs_GetLastError();
}

static int dfs_yfile_ioctl(yaffs_dfs_fd_t *file, int cmd, void *args)
{
    RT_UNUSED(file);
    RT_UNUSED(cmd);
    RT_UNUSED(args);
    return -ENOSYS;
}

static yaffs_rw_ret_t dfs_yfile_read(yaffs_dfs_fd_t *file, void *buf, size_t len)
{
    int fd;
    int char_read;

    fd = (int)((rt_base_t)file->data) - 1;
    yaffs_lseek(fd, file->pos, SEEK_SET);
    char_read = yaffs_read(fd, buf, len);
    if (char_read < 0)
        return yaffsfs_GetLastError();

    file->pos = yaffs_lseek(fd, 0, SEEK_CUR);
    return char_read;
}

static yaffs_rw_ret_t dfs_yfile_write(yaffs_dfs_fd_t *file, const void *buf, size_t len)
{
    int fd;
    int char_write;

    fd = (int)((rt_base_t)file->data) - 1;
    yaffs_lseek(fd, file->pos, SEEK_SET);
    char_write = yaffs_write(fd, buf, len);
    if (char_write < 0)
        return yaffsfs_GetLastError();

    file->pos = yaffs_lseek(fd, 0, SEEK_CUR);
    if ((size_t)file->pos > (size_t)YAFFS_FILE_SIZE(file))
        YAFFS_FILE_SIZE(file) = file->pos;

    return char_write;
}

static int dfs_yfile_flush(yaffs_dfs_fd_t *file)
{
    int fd;
    int result;

    fd = (int)((rt_base_t)file->data) - 1;
    result = yaffs_flush(fd);
    if (result < 0)
        return yaffsfs_GetLastError();

    return 0;
}

static yaffs_off_t dfs_yfile_lseek(yaffs_dfs_fd_t *file, yaffs_off_t offset)
{
    int fd;
    yaffs_off_t result;

    fd = (int)((rt_base_t)file->data) - 1;
    result = yaffs_lseek(fd, offset, SEEK_SET);
    if (result < 0)
        return yaffsfs_GetLastError();

    file->pos = result;
    return result;
}

static int dfs_yfile_getdents(yaffs_dfs_fd_t *file, struct dirent *dirp, uint32_t count)
{
    rt_uint32_t index;
    struct dirent *d;
    yaffs_DIR *dir;
    struct yaffs_dirent *yaffs_d;

    dir = (yaffs_DIR *)(file->data);
    RT_ASSERT(dir != RT_NULL);

    count = (count / sizeof(struct dirent)) * sizeof(struct dirent);
    if (count == 0)
        return -EINVAL;

    index = 0;
    while (1)
    {
        d = dirp + index;

        yaffs_d = yaffs_readdir(dir);
        if (yaffs_d == RT_NULL)
        {
            if (yaffsfs_GetLastError() == EBADF)
                return -EBADF;

            break;
        }

        d->d_type = (yaffs_d->d_type == DT_DIR) ? DT_DIR : DT_REG;
        d->d_namlen = (rt_uint8_t)rt_strlen(yaffs_d->d_name);
        d->d_reclen = (rt_uint16_t)sizeof(struct dirent);
        rt_strncpy(d->d_name, yaffs_d->d_name, sizeof(d->d_name) - 1);
        d->d_name[sizeof(d->d_name) - 1] = '\0';

        index++;
        if (index * sizeof(struct dirent) >= count)
            break;
    }

    return index * sizeof(struct dirent);
}

static int dfs_yaffs_mount(struct dfs_filesystem *fs, unsigned long rwflag, const void *data)
{
    struct yaffs_dev *dev;

    RT_UNUSED(rwflag);
    RT_UNUSED(data);

    if (yaffs_mount(fs->path) < 0)
        return yaffsfs_GetLastError();

    dev = (struct yaffs_dev *)yaffs_getdev(fs->path);
    if (dev == RT_NULL)
        return -ENODEV;

    fs->data = yaffs_root(dev);
    return 0;
}

static int dfs_yaffs_unmount(struct dfs_filesystem *fs)
{
    if (yaffs_unmount(fs->path) < 0)
        return yaffsfs_GetLastError();

    fs->data = RT_NULL;
    return 0;
}

#if (RT_VER_NUM >= 0x50000)
static int dfs_yaffs_mkfs(rt_device_t dev_id, const char *fs_name)
#else
static int dfs_yaffs_mkfs(rt_device_t dev_id)
#endif
{
    extern int yaffs_format_reldev(struct yaffs_dev *dev,
                                   int unmount_flag,
                                   int force_unmount_flag,
                                   int remount_flag);
    rt_mtd_nand_t mtd;

#if (RT_VER_NUM >= 0x50000)
    RT_UNUSED(fs_name);
#endif
    mtd = (rt_mtd_nand_t)dev_id;
    RT_ASSERT(mtd);

    if (!mtd->priv)
        return -EINVAL;

    return (yaffs_format_reldev((struct yaffs_dev *)mtd->priv, 1, 1, 1) == 0) ? 0 : -EIO;
}

static int dfs_yaffs_statfs(struct dfs_filesystem *fs, struct statfs *buf)
{
    rt_mtd_nand_t mtd;
    struct yaffs_dev *dev;

    RT_ASSERT(fs);
    mtd = (rt_mtd_nand_t)fs->dev_id;
    RT_ASSERT(mtd);

    dev = (struct yaffs_dev *)yaffs_getdev(fs->path);
    if (dev == RT_NULL)
        return -EINVAL;

    buf->f_bsize = mtd->page_size;
    buf->f_blocks = (mtd->block_end - mtd->block_start + 1) * mtd->pages_per_block;
    buf->f_bfree = yaffs_freespace_reldev(dev) / mtd->page_size;

    return 0;
}

static int dfs_yaffs_unlink(struct dfs_filesystem *fs, const char *path)
{
    int result;
    struct yaffs_stat s;
    const char *rel_path = yaffs_rel_path(path);

    if (yaffs_lstat_reldir((struct yaffs_obj *)fs->data, rel_path, &s) < 0)
    {
        return yaffsfs_GetLastError();
    }

    switch (s.st_mode & S_IFMT)
    {
    case S_IFREG:
        result = yaffs_unlink_reldir((struct yaffs_obj *)fs->data, rel_path);
        break;
    case S_IFDIR:
        result = yaffs_rmdir_reldir((struct yaffs_obj *)fs->data, rel_path);
        break;
    default:
        return -1;
    }
    if (result < 0)
        return yaffsfs_GetLastError();

    return 0;
}

static int dfs_yaffs_stat(struct dfs_filesystem *fs, const char *path, struct stat *st)
{
    int result;
    struct yaffs_stat s;
    const char *rel_path = yaffs_rel_path(path);

    result = yaffs_stat_reldir((struct yaffs_obj *)fs->data, rel_path, &s);
    if (result < 0)
        return yaffsfs_GetLastError();

    st->st_dev = 0;
    st->st_mode = s.st_mode;
    st->st_size = s.st_size;
    st->st_mtime = s.yst_mtime;

    return 0;
}

static int dfs_yaffs_rename(struct dfs_filesystem *fs, const char *oldpath, const char *newpath)
{
    int result;

    result = yaffs_rename_reldir((struct yaffs_obj *)fs->data,
                                 yaffs_rel_path(oldpath),
                                 yaffs_rel_path(newpath));

    if (result < 0)
        return yaffsfs_GetLastError();

    return 0;
}

static const struct dfs_file_ops _fops =
{
    dfs_yfile_open,
    dfs_yfile_close,
    dfs_yfile_ioctl,
    dfs_yfile_read,
    dfs_yfile_write,
    dfs_yfile_flush,
    dfs_yfile_lseek,
    dfs_yfile_getdents,
    RT_NULL, /* poll interface */
};

static const struct dfs_filesystem_ops dfs_yaffs_ops =
{
    "yaffs",
    DFS_FS_FLAG_DEFAULT,
    &_fops,

    dfs_yaffs_mount,
    dfs_yaffs_unmount,
    dfs_yaffs_mkfs,
    dfs_yaffs_statfs,

    dfs_yaffs_unlink,
    dfs_yaffs_stat,
    dfs_yaffs_rename,
};

int dfs_yaffs_init(void)
{
    yaffsfs_OSInitialisation();
    return dfs_register(&dfs_yaffs_ops);
}
INIT_COMPONENT_EXPORT(dfs_yaffs_init);
