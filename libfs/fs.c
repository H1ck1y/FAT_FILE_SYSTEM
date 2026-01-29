#include <assert.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "disk.h"
#include "fs.h"

#define FAT_EOC 0XFFFF

struct __attribute__((packed)) superblock {
    char sig[8];
    uint16_t total_b;
    uint16_t b_index_root;
    uint16_t datab_start_index;
    uint16_t num_data_b;
    uint8_t num_fat_b;
    uint8_t padding[4079];
};

static struct superblock super;

// fat
static uint16_t *FAT = NULL;

// root dir
struct __attribute__((packed)) file {
    char filename[16];
    uint32_t filesize;
    uint16_t first_index;
    uint8_t padding[10];
};


static struct file root[128];

static int mount = 0;

struct open_file_table {
    int used;             // 0 = not use, 1 = in use
    int root_index;     
    size_t offset;        
};

static struct open_file_table openft[FS_OPEN_MAX_COUNT];


int fs_mount(const char *diskname)
{
    if (mount)
        return -1;
    
    
    if (diskname == NULL)
        return -1;

    if (block_disk_open(diskname) < 0)
        return -1;

    int status = block_read(0, &super);
    if (status == -1) {
        block_disk_close();
        return -1;
    }

    // check sig
    if (strncmp(super.sig, "ECS150FS", 8) != 0) {
        block_disk_close();
        return -1;
    }

    // check total
    if (super.total_b != block_disk_count()) {
        block_disk_close();
        return -1;
    }

    // he FAT (starting at block index #1 and spanning 4 blocks). The data block
    // start index will be 6
    int last_fat_index = super.num_fat_b;
    if (1 + last_fat_index != super.b_index_root) {
        block_disk_close();
        return -1;
    }

    if (super.b_index_root + 1 != super.datab_start_index) {
        block_disk_close();
        return -1;
    }

    FAT = malloc(super.num_fat_b * BLOCK_SIZE);

    for (uint16_t i = 0; i < super.num_fat_b; i++) {
        if (block_read(1 + i, FAT + i * (BLOCK_SIZE / sizeof(uint16_t))) < 0) {
            free(FAT);
            block_disk_close();
            return -1;
        }
    }

    if (block_read(super.b_index_root, root) < 0) {
        free(FAT);
        block_disk_close();
        return -1;
    }


    for (int i = 0; i < FS_OPEN_MAX_COUNT; i++) {
        openft[i].used = 0;
        openft[i].root_index = -1;
        openft[i].offset = 0;
    }

    mount = 1;
    return 0;
}


int fs_umount(void)
{
    // not mounted
    if (mount == 0) {
        return -1;
    }

    free(FAT);
    block_disk_close();
    mount = 0;
    //
    return 0;
}

int fs_info(void)
{
    /* TODO */
    if (mount == 0) {
        return -1;
    }

    int fatfree = 0;
    int rdir = 0;
    for (size_t i = 0; i < super.num_data_b; i++) {
        if (FAT[i] == 0) {
            fatfree++;
        }
    }

    for (size_t i = 0; i < FS_FILE_MAX_COUNT; i++) {
        if (root[i].filename[0] == 0) {
            rdir++;
        }
    }

    printf("FS Info:\n");
    printf("total_blk_count=%u\n", super.total_b);
    printf("fat_blk_count=%u\n", super.num_fat_b);
    printf("rdir_blk=%u\n", super.b_index_root);
    printf("data_blk=%u\n", super.datab_start_index);
    printf("data_blk_count=%u\n", super.num_data_b);
    printf("fat_free_ratio=%u/%u\n", fatfree, super.num_data_b);
    printf("rdir_free_ratio=%u/%u\n", rdir, FS_FILE_MAX_COUNT);
    return 0;
}


int validate_filename(const char *filename) {
    if (filename == NULL)
        return -1;

    int len = 0;
    int null_found = 0;

    for (len = 0; len < FS_FILENAME_LEN + 1; len++) {
        if (filename[len] == '\0') {
            null_found = 1;
            break;
        }
    }

    if (!null_found)
        return -1;

    if (len == 0)
        return -1;

    if (len >= FS_FILENAME_LEN)
        return -1;

    return 0;  
}

int fs_create(const char *filename) { 
    //-1 if no FS is currently mounted
    if (mount == 0){
        return -1;
    }

    //if @filename is invalid
    if (validate_filename(filename) == -1){
        return -1;
    }

    //if a file named @filename already exists
    for (int i = 0; i < FS_FILE_MAX_COUNT; i++) {
        if (root[i].filename[0] == '\0')
            continue;

        if (strcmp(root[i].filename, filename) == 0) {
            return -1;
        }
    }

    //or if the root directory already contains %FS_FILE_MAX_COUNT files
    int empty_index = -1;   
    for (int i = 0; i < FS_FILE_MAX_COUNT; i++) {
        if (root[i].filename[0] == '\0') {
            empty_index = i;
            break;
        }
    }
    if (empty_index == -1)
        return -1;  


    memset(&root[empty_index], 0, sizeof(struct file));
    strncpy(root[empty_index].filename, filename, FS_FILENAME_LEN);
    root[empty_index].filesize = 0;
    root[empty_index].first_index = FAT_EOC;


    block_write(super.b_index_root, root);
    return 0;
}

int fs_delete(const char *filename) {
    if (mount == 0){
        return -1;
    }

    if (validate_filename(filename) == -1){
        return -1;
    }

    //file does not exist
    int index = -1;
    for (int i = 0; i < FS_FILE_MAX_COUNT; i++) {
        if (strcmp(root[i].filename, filename) == 0) {
            index = i;
            break;
        }
    }

    if (index == -1)
        return -1;

    //file already open
    for (int i = 0; i < FS_OPEN_MAX_COUNT; i++) {
        if (openft[i].used && openft[i].root_index == index) {
        return -1;   // cannot delete while open
        }
    }

    uint16_t firstfat = root[index].first_index;

    uint16_t cur = firstfat;

    while (cur != FAT_EOC){
        uint16_t next = FAT[cur];
        FAT[cur] = 0;
        cur = next;
    }

    //clear root index
    memset(&root[index], 0, sizeof(struct file));

    size_t entries_per_block = BLOCK_SIZE / sizeof(uint16_t);
    for (uint16_t i = 0; i < super.num_fat_b; i++) {
        if (block_write(1 + i, FAT + i * entries_per_block) < 0) {
            return -1;
        }
    }

    block_write(super.b_index_root, root);
    return 0;
}

int fs_ls(void) { 
    if (mount == 0){
        return -1;
    }
    printf("FS Ls:\n");
    for (int i = 0; i < FS_FILE_MAX_COUNT; i++) {
        if (root[i].filename[0] != '\0'){
            printf("file: %s, size: %u, data_blk: %u\n",root[i].filename,root[i].filesize,root[i].first_index);
        }
    }
    return 0;
}       



int fs_open(const char *filename) {
    if (mount == 0){
        return -1;
    }

    //if @filename is invalid
    if (validate_filename(filename) == -1){
        return -1;
    }

    //file exist
    int index = -1;
    for (int i = 0; i < FS_FILE_MAX_COUNT; i++) {
        if (strcmp(root[i].filename, filename) == 0) {
            index = i;
            break;
        }
    }
    
    if (index == -1)
        return -1;

    
    int fdnumber = -1;
    int flag = 0; //represent if fd table is not full
    for (size_t i = 0; i < FS_OPEN_MAX_COUNT; i++){
        if (openft[i].used == 0){
            flag = 1;
            openft[i].used = 1;
            openft[i].root_index = index;
            openft[i].offset = 0;
            fdnumber = i;
            break;
        }
    }

    if (flag == 0){
        return -1;
    }
    return fdnumber;
}

int fs_close(int fd) { 
    if (mount == 0){
        return -1;
    }


    if (fd < 0 || fd >= FS_OPEN_MAX_COUNT)
        return -1;

    if (openft[fd].used == 0)
        return -1;

    openft[fd].used = 0;
    openft[fd].root_index = -1;
    openft[fd].offset = -1;
    return 0;
}


int fs_stat(int fd) { 
    if (mount == 0){
        return -1;
    }

    if (fd < 0 || fd >= FS_OPEN_MAX_COUNT)
        return -1;

    if (openft[fd].used == 0)
        return -1;

    int rootindex = openft[fd].root_index;
    uint32_t size = root[rootindex].filesize;
    
    return size;
    }



int fs_lseek(int fd, size_t offset) { 
    if (mount == 0){
        return -1;
    }

    if (fd < 0 || fd >= FS_OPEN_MAX_COUNT)
        return -1;

    if (openft[fd].used == 0)
        return -1;

    if (offset > fs_stat(fd)){
        return -1;
    }

    openft[fd].offset = offset;
    return 0;

 }

char bouncebuffer[BLOCK_SIZE];

int fs_write(int fd, void *buf, size_t count) {

    if (mount == 0)
        return -1;

    if (fd < 0 || fd >= FS_OPEN_MAX_COUNT)
        return -1;

    if (openft[fd].used == 0)
        return -1;

    if (buf == NULL)
        return -1;

    if (count == 0)
        return 0;

    int rootindex =  openft[fd].root_index;
    uint32_t filesize  = root[rootindex].filesize;
    size_t start_offset = openft[fd].offset;

    uint16_t fistblock = start_offset / BLOCK_SIZE;
    size_t   starting_offset = start_offset % BLOCK_SIZE;

    uint16_t first_fat = root[rootindex].first_index;

    /* newfile*/
    if (first_fat == FAT_EOC) {
        int new = -1;
        for (uint16_t i = 0; i < super.num_data_b; i++) {
            if (FAT[i] == 0) { 
                new = i; 
                break; }
        }
        root[rootindex].first_index = new;
        FAT[new] = FAT_EOC;
        first_fat = new;
    }

    /*find corresponding data block */
    for(size_t index = 0; index < fistblock; index++){
        if (first_fat == FAT_EOC)
            return -1;
        first_fat = FAT[first_fat];
    }

    /* expand case*/
    if ((start_offset + count) > filesize) {

        size_t left = count;
        size_t total_write = 0;

        size_t firstblockwrite = BLOCK_SIZE - starting_offset;

        if (firstblockwrite > left)
            firstblockwrite = left;

        /* first partial block */
        block_read(super.datab_start_index + first_fat, bouncebuffer);
        memcpy(bouncebuffer + starting_offset, buf, firstblockwrite);
        block_write(super.datab_start_index + first_fat, bouncebuffer);

        left -= firstblockwrite;
        total_write += firstblockwrite;
        openft[fd].offset += firstblockwrite;

        uint16_t cur = first_fat;

        /* whole middle blocks */
        while (left >= BLOCK_SIZE) {

            /* expand FAT if needed */
            if (FAT[cur] == FAT_EOC) {
                int new = -1;
                for (uint16_t i = 0; i < super.num_data_b; i++) {
                    if (FAT[i] == 0) { 
                        new = i; 
                        break; }
                }

                FAT[cur] = new;
                FAT[new] = FAT_EOC;
            }

            cur = FAT[cur];

            memcpy(bouncebuffer, (char*)buf + total_write, BLOCK_SIZE);
            block_write(super.datab_start_index + cur, bouncebuffer);

            left        -= BLOCK_SIZE;
            total_write += BLOCK_SIZE;
            openft[fd].offset += BLOCK_SIZE;
        }

        /* last partial block */
        if (left > 0){

            if (FAT[cur] == FAT_EOC) {
                int new = -1;
                for (uint16_t i = 0; i < super.num_data_b; i++) {
                    if (FAT[i] == 0) { 
                        new = i; 
                        break; 
                    }
                }
                FAT[cur] = new;
                FAT[new] = FAT_EOC;
            }

            cur = FAT[cur];

            block_read(super.datab_start_index + cur, bouncebuffer);
            memcpy(bouncebuffer, (char*)buf + total_write, left);
            block_write(super.datab_start_index + cur, bouncebuffer);

            total_write += left;
            openft[fd].offset += left;
        }

        /* update filesize */
        if (openft[fd].offset > root[rootindex].filesize)
            root[rootindex].filesize = openft[fd].offset;

        /* update FAT */
        size_t entries_per_block = BLOCK_SIZE / sizeof(uint16_t);
        for (uint16_t i = 0; i < super.num_fat_b; i++) {
            block_write(1 + i, FAT + (i * entries_per_block));
        }

        /* update root */
        block_write(super.b_index_root, root);

        return total_write;


    /* no need to expand*/
    } else {

        /* write to first block */
        size_t firstblockwrite = BLOCK_SIZE - starting_offset;

        if (count > firstblockwrite){

            block_read(super.datab_start_index + first_fat, bouncebuffer);
            memcpy(bouncebuffer + starting_offset, buf, firstblockwrite);
            block_write(super.datab_start_index + first_fat, bouncebuffer);

            size_t remain = count - firstblockwrite;
            size_t total_write = firstblockwrite;
            openft[fd].offset += firstblockwrite;

            uint16_t cur = first_fat;
            cur = FAT[cur];

            /* middle whole part*/
            while(remain >= BLOCK_SIZE){
                memcpy(bouncebuffer, (char*)buf + total_write, BLOCK_SIZE);
                block_write(super.datab_start_index + cur, bouncebuffer);

                total_write  += BLOCK_SIZE;
                remain -= BLOCK_SIZE;
                openft[fd].offset += BLOCK_SIZE;

                cur = FAT[cur];
            }

            /* last partial block */
            if (remain > 0) {
                block_read(super.datab_start_index + cur, bouncebuffer);
                memcpy(bouncebuffer, (char*)buf + total_write, remain);
                block_write(super.datab_start_index + cur, bouncebuffer);
                openft[fd].offset += remain;
                total_write += remain;
            }

            return total_write;

        } else {
            block_read(super.datab_start_index + first_fat, bouncebuffer);
            memcpy(bouncebuffer + starting_offset, buf, count);
            block_write(super.datab_start_index + first_fat, bouncebuffer);

            openft[fd].offset += count;
            return count;
        }
    }
}




int fs_read(int fd, void *buf, size_t count) {

    if (mount == 0)
        return -1;

    if (fd < 0 || fd >= FS_OPEN_MAX_COUNT)
        return -1;

    if (openft[fd].used == 0)
        return -1;

    if (buf == NULL)
        return -1;

    if (count == 0)
        return 0;
    


    //get the start offset first
    size_t start_offset = openft[fd].offset;
    uint16_t fistblock = start_offset / BLOCK_SIZE;
    size_t  starting_offset = start_offset % BLOCK_SIZE;

    int rootindex = openft[fd].root_index;
    uint32_t filesize = root[rootindex].filesize;


    if (start_offset > filesize)
        return -1;

    if (start_offset == filesize)
        return 0;


    //if exceed, just to read to the end of the file
    size_t remain = filesize - start_offset;
    if (count > remain)
        count = remain;

    uint16_t first_fat = root[rootindex].first_index;


    if (first_fat == FAT_EOC)
        return 0;


    for(size_t index = 0; index < fistblock; index++){
        if (first_fat == FAT_EOC)
            return -1;
        first_fat = FAT[first_fat];
    }

    //read the first part
    size_t firstblockread = BLOCK_SIZE - starting_offset;

    if (block_read(super.datab_start_index + first_fat, bouncebuffer) < 0)
        return -1;

    if (count > firstblockread){

        memcpy(buf, bouncebuffer + starting_offset, firstblockread);

        size_t left = count - firstblockread;
        size_t total_read = firstblockread;
        openft[fd].offset += firstblockread;
        
        first_fat = FAT[first_fat];
        starting_offset = 0;

        //break
        if (first_fat == FAT_EOC)
            return total_read;

        //interal whole part(4096)
        while (left > BLOCK_SIZE){

            if (block_read(super.datab_start_index + first_fat,
                           (char*)buf + total_read) < 0)
                return -1;

            total_read  += BLOCK_SIZE;
            left  -= BLOCK_SIZE;
            openft[fd].offset += BLOCK_SIZE;

            first_fat = FAT[first_fat];
            if (first_fat == FAT_EOC)
                return total_read;
        }
        
        //remaining part
        if (block_read(super.datab_start_index + first_fat, bouncebuffer) < 0)
            return -1;

        memcpy((char*)buf + total_read, bouncebuffer, left);
        
        total_read += left;
        openft[fd].offset += left;
        
        return total_read;
    
    } else {
        if (block_read(super.datab_start_index + first_fat, bouncebuffer) < 0)
            return -1;

        memcpy(buf, bouncebuffer + starting_offset, count);
        openft[fd].offset += count;
        return count;
    }
}
