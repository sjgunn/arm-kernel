#include "fat32.h"

#include <stdint.h>
#include <string.h>

#define FAT32_SECTOR_SIZE 512

struct fat32_volume
{
    fat32_read_sector_t read_sector;
    fat32_write_sector_t write_sector;
    fat32_write_sectors_t write_sectors;
    uint32_t first_sector;
    uint32_t fat_sector;
    uint32_t data_sector;
    uint32_t root_cluster;
    uint32_t sectors_per_fat;
    uint32_t cluster_size;
    uint32_t total_clusters;
    uint16_t bytes_per_sector;
    uint8_t sectors_per_cluster;
    uint8_t fats;
    bool mounted;
    uint32_t allocation_hint;
    uint8_t partition_type;
    uint32_t disk_signature;
    uint32_t partition_start;
    uint32_t partition_sectors;
};

static struct fat32_volume volume;

static uint16_t le16(const uint8_t *data)
{
    return (uint16_t)data[0] | (uint16_t)data[1] << 8;
}

static uint32_t le32(const uint8_t *data)
{
    return (uint32_t)data[0] | (uint32_t)data[1] << 8 |
           (uint32_t)data[2] << 16 | (uint32_t)data[3] << 24;
}

static uint32_t cluster_sector(uint32_t cluster)
{
    return volume.data_sector + (cluster - 2) * volume.sectors_per_cluster;
}

static uint32_t next_cluster(uint32_t cluster, enum vfs_status *status)
{
    uint8_t sector[FAT32_SECTOR_SIZE];
    uint32_t fat_offset = cluster * 4;
    *status = volume.read_sector(volume.fat_sector + fat_offset / volume.bytes_per_sector, sector);
    if (*status != VFS_OK)
    {
        return 0x0ffffff8;
    }

    return le32(sector + fat_offset % volume.bytes_per_sector) & 0x0fffffff;
}

enum vfs_status fat32_mount(fat32_read_sector_t read_sector, fat32_write_sector_t write_sector,
                            fat32_write_sectors_t write_sectors)
{
    if (!read_sector || !write_sector || !write_sectors)
    {
        return VFS_INVALID;
    }

    uint8_t sector[FAT32_SECTOR_SIZE];
    enum vfs_status status = read_sector(0, sector);
    if (status != VFS_OK)
    {
        return status;
    }

    uint32_t first_sector = 0;
    uint8_t partition_type = 0;
    uint32_t disk_signature = 0;
    uint32_t partition_sectors = 0;
    if (sector[510] == 0x55 && sector[511] == 0xaa)
    {
        disk_signature = le32(sector + 440);
        for (unsigned entry = 0; entry < 4; entry++)
        {
            const uint8_t *partition = sector + 446 + entry * 16;
            if (partition[4] == 0x0b || partition[4] == 0x0c)
            {
                first_sector = le32(partition + 8);
                partition_sectors = le32(partition + 12);
                partition_type = partition[4];
                break;
            }
        }
    }

    if (!first_sector)
    {
        return VFS_NOT_FOUND;
    }

    status = read_sector(first_sector, sector);
    if (status != VFS_OK || sector[510] != 0x55 || sector[511] != 0xaa)
    {
        return status == VFS_OK ? VFS_NO_MEDIA : status;
    }

    uint16_t bytes_per_sector = le16(sector + 11);
    uint8_t sectors_per_cluster = sector[13];
    uint16_t reserved = le16(sector + 14);
    uint8_t fats = sector[16];
    uint16_t root_entries = le16(sector + 17);
    uint32_t total_sectors = le16(sector + 19);
    if (!total_sectors)
    {
        total_sectors = le32(sector + 32);
    }

    uint32_t sectors_per_fat = le32(sector + 36);
    uint32_t root_cluster = le32(sector + 44);
    if (memcmp(sector + 82, "FAT32   ", 8) != 0 || bytes_per_sector != FAT32_SECTOR_SIZE ||
        !sectors_per_cluster || (sectors_per_cluster & (sectors_per_cluster - 1)) ||
        !reserved || !fats || root_entries || !total_sectors || !sectors_per_fat ||
        root_cluster < 2)
    {
        return VFS_NOT_FOUND;
    }

    uint32_t first_data = reserved + fats * sectors_per_fat;
    if (first_data >= total_sectors)
    {
        return VFS_NO_MEDIA;
    }

    volume = (struct fat32_volume){
        .read_sector = read_sector,
        .write_sector = write_sector,
        .write_sectors = write_sectors,
        .first_sector = first_sector,
        .fat_sector = first_sector + reserved,
        .data_sector = first_sector + first_data,
        .root_cluster = root_cluster,
        .sectors_per_fat = sectors_per_fat,
        .cluster_size = (uint32_t)bytes_per_sector * sectors_per_cluster,
        .total_clusters = (total_sectors - first_data) / sectors_per_cluster,
        .bytes_per_sector = bytes_per_sector,
        .sectors_per_cluster = sectors_per_cluster,
        .fats = fats,
        .mounted = true,
    };
    volume.partition_type = partition_type;
    volume.disk_signature = disk_signature;
    volume.partition_start = first_sector;
    volume.partition_sectors = partition_sectors;
    return VFS_OK;
}

static void short_name(const uint8_t *entry, char *name)
{
    bool lowercase_base = entry[12] & 0x08;
    bool lowercase_extension = entry[12] & 0x10;
    size_t used = 0;
    for (unsigned i = 0; i < 8; i++)
    {
        if (entry[i] != ' ')
        {
            name[used++] = lowercase_base && entry[i] >= 'A' && entry[i] <= 'Z' ?
                           entry[i] + 32 : entry[i];
        }
    }

    bool extension = false;
    for (unsigned i = 8; i < 11; i++)
    {
        if (entry[i] != ' ')
        {
            if (!extension)
            {
                name[used++] = '.';
                extension = true;
            }

            name[used++] = lowercase_extension && entry[i] >= 'A' && entry[i] <= 'Z' ?
                           entry[i] + 32 : entry[i];
        }
    }

    name[used] = '\0';
}

static bool name_equal(const uint8_t *entry, const char *name)
{
    char short_text[13];
    short_name(entry, short_text);
    if (strlen(name) != strlen(short_text))
    {
        return false;
    }

    for (size_t i = 0; name[i]; i++)
    {
        char a = name[i] >= 'a' && name[i] <= 'z' ? name[i] - 32 : name[i];
        char b = short_text[i] >= 'a' && short_text[i] <= 'z' ? short_text[i] - 32 : short_text[i];
        if (a != b)
        {
            return false;
        }
    }

    return true;
}

static enum vfs_status find_directory_entry(uint32_t directory_cluster, const char *name,
                                            uint8_t *entry, uint32_t *entry_sector,
                                            unsigned *entry_offset)
{
    uint8_t sector[FAT32_SECTOR_SIZE];
    uint32_t cluster = directory_cluster;
    while (cluster >= 2 && cluster < 0x0ffffff8)
    {
        for (uint32_t offset = 0; offset < volume.sectors_per_cluster; offset++)
        {
            enum vfs_status status = volume.read_sector(cluster_sector(cluster) + offset, sector);
            if (status != VFS_OK)
            {
                return status;
            }

            for (unsigned i = 0; i < FAT32_SECTOR_SIZE; i += 32)
            {
                const uint8_t *candidate = sector + i;
                if (!candidate[0])
                {
                    return VFS_NO_MEDIA;
                }

                if (candidate[0] == 0xe5 || candidate[11] == 0x0f ||
                    (candidate[11] & 0x08) || !name_equal(candidate, name))
                {
                    continue;
                }

                memcpy(entry, candidate, 32);
                *entry_sector = cluster_sector(cluster) + offset;
                *entry_offset = i;
                return VFS_OK;
            }
        }

        enum vfs_status status;
        cluster = next_cluster(cluster, &status);
        if (status != VFS_OK)
        {
            return status;
        }
    }

    return VFS_NO_MEDIA;
}

static enum vfs_status resolve(const char *path, uint8_t *entry, bool *directory)
{
    if (!path || path[0] != '/')
    {
        return VFS_INVALID;
    }

    uint32_t cluster = volume.root_cluster;
    if (path[1] == '\0')
    {
        memset(entry, 0, 32);
        entry[20] = (uint8_t)(cluster >> 16);
        entry[21] = (uint8_t)(cluster >> 24);
        entry[26] = (uint8_t)cluster;
        entry[27] = (uint8_t)(cluster >> 8);
        entry[11] = 0x10;
        if (directory)
        {
            *directory = true;
        }

        return VFS_OK;
    }

    char component[32];
    const char *cursor = path + 1;
    for (;;)
    {
        size_t length = 0;
        while (*cursor && *cursor != '/')
        {
            if (length + 1 >= sizeof component)
            {
                return VFS_INVALID;
            }

            component[length++] = *cursor++;
        }

        component[length] = '\0';
        uint32_t entry_sector;
        unsigned entry_offset;
        enum vfs_status status = find_directory_entry(cluster, component, entry, &entry_sector, &entry_offset);
        (void)entry_sector;
        (void)entry_offset;
        if (status != VFS_OK)
        {
            return status;
        }

        bool is_directory = entry[11] & 0x10;
        if (*cursor)
        {
            if (!is_directory)
            {
                return VFS_INVALID;
            }

            cluster = ((uint32_t)le16(entry + 20) << 16) | le16(entry + 26);
            cursor++;
            continue;
        }

        if (directory)
        {
            *directory = is_directory;
        }

        return VFS_OK;
    }
}

enum vfs_status fat32_list(const char *path, struct vfs_dir_entry *entries, size_t capacity,
                           size_t *used, uint64_t *total_size)
{
    uint8_t entry[32];
    bool directory;
    enum vfs_status status = resolve(path, entry, &directory);
    if (status != VFS_OK || !directory || !entries || !capacity || !used || !total_size)
    {
        return status == VFS_OK ? VFS_INVALID : status;
    }

    uint8_t sector[FAT32_SECTOR_SIZE];
    uint32_t cluster = ((uint32_t)le16(entry + 20) << 16) | le16(entry + 26);
    *used = 0;
    *total_size = 0;
    while (cluster >= 2 && cluster < 0x0ffffff8)
    {
        for (uint32_t offset = 0; offset < volume.sectors_per_cluster; offset++)
        {
            status = volume.read_sector(cluster_sector(cluster) + offset, sector);
            if (status != VFS_OK)
            {
                return status;
            }

            for (unsigned i = 0; i < FAT32_SECTOR_SIZE; i += 32)
            {
                const uint8_t *entry = sector + i;
                if (entry[0] == 0)
                {
                    return VFS_OK;
                }

                if (entry[0] == 0xe5 || entry[11] == 0x0f || (entry[11] & 0x08))
                {
                    continue;
                }

                char name[13];
                short_name(entry, name);
                if (*used >= capacity)
                {
                    return VFS_IO;
                }

                struct vfs_dir_entry *item = &entries[*used];
                memset(item, 0, sizeof *item);
                size_t name_length = strlen(name);
                if (name_length >= sizeof item->name)
                {
                    name_length = sizeof item->name - 1;
                }

                memcpy(item->name, name, name_length);
                item->name[name_length] = '\0';
                item->attributes = entry[11];
                item->created_time = le16(entry + 14);
                item->created_date = le16(entry + 16);
                item->modified_time = le16(entry + 22);
                item->modified_date = le16(entry + 24);
                item->size = le32(entry + 28);
                if (!(item->attributes & 0x10))
                {
                    *total_size += item->size;
                }

                (*used)++;
            }
        }

        cluster = next_cluster(cluster, &status);
        if (status != VFS_OK)
        {
            return status;
        }
    }

    return VFS_OK;
}

enum vfs_status fat32_stat(const char *path, bool *directory)
{
    uint8_t entry[32];
    return resolve(path, entry, directory);
}

enum vfs_status fat32_read_at(const char *path, uint32_t file_offset, void *output, size_t capacity, size_t *used)
{
    uint8_t entry[32];
    bool directory;
    enum vfs_status status = resolve(path, entry, &directory);
    if (status != VFS_OK || directory || !output || !used)
    {
        return status == VFS_OK ? VFS_INVALID : status;
    }

    uint32_t size = le32(entry + 28);
    if (file_offset >= size)
    {
        *used = 0;
        return VFS_OK;
    }

    size_t remaining = size - file_offset;
    if (remaining > capacity)
    {
        remaining = capacity;
    }

    uint32_t cluster = ((uint32_t)le16(entry + 20) << 16) | le16(entry + 26);
    uint32_t skip = file_offset;
    uint8_t *destination = output;
    *used = 0;
    uint8_t sector[FAT32_SECTOR_SIZE];
    while (remaining && cluster >= 2 && cluster < 0x0ffffff8)
    {
        for (uint32_t offset = 0; offset < volume.sectors_per_cluster && remaining; offset++)
        {
            status = volume.read_sector(cluster_sector(cluster) + offset, sector);
            if (status != VFS_OK)
            {
                return status;
            }

            size_t sector_skip = skip < FAT32_SECTOR_SIZE ? skip : FAT32_SECTOR_SIZE;
            skip -= sector_skip;
            size_t available = FAT32_SECTOR_SIZE - sector_skip;
            if (!available)
            {
                continue;
            }

            size_t count = remaining < available ? remaining : available;
            memcpy(destination, sector + sector_skip, count);
            destination += count;
            *used += count;
            remaining -= count;
        }

        cluster = next_cluster(cluster, &status);
        if (status != VFS_OK)
        {
            return status;
        }
    }

    return VFS_OK;
}

enum vfs_status fat32_read(const char *path, void *output, size_t capacity, size_t *used)
{
    return fat32_read_at(path, 0, output, capacity, used);
}

enum vfs_status fat32_touch(const char *path)
{
    if (!volume.mounted || !path || path[0] != '/' || strchr(path + 1, '/'))
    {
        return VFS_INVALID;
    }

    uint8_t entry[32];
    bool directory;
    enum vfs_status status = resolve(path, entry, &directory);
    if (status == VFS_OK)
    {
        return VFS_OK;
    }

    const char *name = path + 1;
    if (!*name || strlen(name) > 12)
    {
        return VFS_INVALID;
    }

    uint8_t short_entry[32] = {0};
    memset(short_entry, ' ', 11);
    const char *dot = strchr(name, '.');
    size_t base_length = dot ? (size_t)(dot - name) : strlen(name);
    size_t extension_length = dot ? strlen(dot + 1) : 0;
    if (!base_length || base_length > 8 || extension_length > 3)
    {
        return VFS_INVALID;
    }

    for (size_t i = 0; i < base_length; i++)
    {
        short_entry[i] = name[i] >= 'a' && name[i] <= 'z' ? name[i] - 32 : name[i];
    }

    for (size_t i = 0; i < extension_length; i++)
    {
        short_entry[8 + i] = dot[1 + i] >= 'a' && dot[1 + i] <= 'z' ?
                             dot[1 + i] - 32 : dot[1 + i];
    }

    bool lowercase_base = true;
    bool lowercase_extension = extension_length != 0;
    for (size_t i = 0; i < base_length; i++)
    {
        lowercase_base &= name[i] >= 'a' && name[i] <= 'z';
    }

    for (size_t i = 0; dot && i < extension_length; i++)
    {
        lowercase_extension &= dot[1 + i] >= 'a' && dot[1 + i] <= 'z';
    }

    short_entry[12] = (lowercase_base ? 0x08 : 0) |
                      (lowercase_extension ? 0x10 : 0);
    short_entry[11] = 0x20;
    uint8_t sector[FAT32_SECTOR_SIZE];
    uint32_t cluster = volume.root_cluster;
    while (cluster >= 2 && cluster < 0x0ffffff8)
    {
        for (uint32_t offset = 0; offset < volume.sectors_per_cluster; offset++)
        {
            uint32_t lba = cluster_sector(cluster) + offset;
            status = volume.read_sector(lba, sector);
            if (status != VFS_OK)
            {
                return status;
            }

            for (unsigned i = 0; i < FAT32_SECTOR_SIZE; i += 32)
            {
                if (sector[i] == 0 || sector[i] == 0xe5)
                {
                    memcpy(sector + i, short_entry, sizeof short_entry);
                    return volume.write_sector(lba, sector);
                }
            }
        }

        cluster = next_cluster(cluster, &status);
        if (status != VFS_OK)
        {
            return status;
        }
    }

    return VFS_IO;
}

static enum vfs_status find_directory(const char *path, uint32_t *cluster, const char **leaf)
{
    if (!path || path[0] != '/')
    {
        return VFS_INVALID;
    }

    const char *name = strrchr(path, '/');
    if (!name || !name[1])
    {
        return VFS_INVALID;
    }

    if (name == path)
    {
        *cluster = volume.root_cluster;
        *leaf = name + 1;
        return VFS_OK;
    }

    char parent[VFS_PATH_SIZE];
    size_t length = (size_t)(name - path);
    if (length >= sizeof parent)
    {
        return VFS_INVALID;
    }

    memcpy(parent, path, length);
    parent[length] = '\0';
    uint8_t entry[32];
    bool directory;
    enum vfs_status status = resolve(parent, entry, &directory);
    if (status != VFS_OK || !directory)
    {
        return status == VFS_OK ? VFS_INVALID : status;
    }

    *cluster = ((uint32_t)le16(entry + 20) << 16) | le16(entry + 26);
    *leaf = name + 1;
    return VFS_OK;
}

static enum vfs_status allocate_cluster(uint32_t *cluster)
{
    uint8_t sector[FAT32_SECTOR_SIZE];
    uint32_t entries_per_sector = volume.bytes_per_sector / 4;
    uint32_t start = volume.allocation_hint >= 2 ? volume.allocation_hint : 2;
    for (uint32_t step = 0; step < volume.total_clusters; step++)
    {
        uint32_t value = 2 + (start - 2 + step) % volume.total_clusters;
        uint32_t fat_sector = volume.fat_sector + value / entries_per_sector;
        enum vfs_status status = volume.read_sector(fat_sector, sector);
        if (status != VFS_OK)
        {
            return status;
        }

        unsigned offset = (value % entries_per_sector) * 4;
        uint32_t current = le32(sector + offset);
        if ((current & 0x0fffffff) != 0)
        {
            continue;
        }

        sector[offset + 0] = 0xf8;
        sector[offset + 1] = 0xff;
        sector[offset + 2] = 0xff;
        sector[offset + 3] = 0x0f;
        status = volume.write_sector(fat_sector, sector);
        for (unsigned copy = 1; copy < volume.fats && status == VFS_OK; copy++)
        {
            status = volume.write_sector(fat_sector + copy * volume.sectors_per_fat, sector);
        }

        *cluster = value;
        volume.allocation_hint = value + 1;
        return status;
    }

    return VFS_IO;
}

static enum vfs_status write_fat_entry(uint32_t cluster, uint32_t next)
{
    uint8_t sector[FAT32_SECTOR_SIZE];
    uint32_t fat_offset = cluster * 4;
    enum vfs_status status = VFS_OK;
    for (uint8_t copy = 0; copy < volume.fats; copy++)
    {
        uint32_t lba = volume.fat_sector + copy * volume.sectors_per_fat +
                       fat_offset / volume.bytes_per_sector;
        status = volume.read_sector(lba, sector);
        if (status != VFS_OK)
        {
            return status;
        }

        unsigned offset = fat_offset % volume.bytes_per_sector;
        sector[offset + 0] = (uint8_t)next;
        sector[offset + 1] = (uint8_t)(next >> 8);
        sector[offset + 2] = (uint8_t)(next >> 16);
        sector[offset + 3] = (uint8_t)(next >> 24);
        status = volume.write_sector(lba, sector);
        if (status != VFS_OK)
        {
            return status;
        }
    }

    return VFS_OK;
}

static enum vfs_status write_entry(uint32_t directory_cluster, const char *name,
                                   uint8_t attributes, uint32_t file_cluster,
                                   uint32_t *written_sector)
{
    const char *dot = strchr(name, '.');
    size_t base_length = dot ? (size_t)(dot - name) : strlen(name);
    size_t extension_length = dot ? strlen(dot + 1) : 0;
    if (!base_length || base_length > 8 || extension_length > 3)
    {
        return VFS_INVALID;
    }

    uint8_t short_entry[32] = {0};
    memset(short_entry, ' ', 11);
    for (size_t i = 0; i < base_length; i++)
    {
        short_entry[i] = name[i] >= 'a' && name[i] <= 'z' ? name[i] - 32 : name[i];
    }

    for (size_t i = 0; i < extension_length; i++)
    {
        short_entry[8 + i] = dot[1 + i] >= 'a' && dot[1 + i] <= 'z' ?
                             dot[1 + i] - 32 : dot[1 + i];
    }

    bool lowercase_base = true;
    bool lowercase_extension = extension_length != 0;
    for (size_t i = 0; i < base_length; i++)
    {
        lowercase_base &= name[i] >= 'a' && name[i] <= 'z';
    }

    for (size_t i = 0; i < extension_length; i++)
    {
        lowercase_extension &= dot[1 + i] >= 'a' && dot[1 + i] <= 'z';
    }

    short_entry[12] = (lowercase_base ? 0x08 : 0) |
                      (lowercase_extension ? 0x10 : 0);
    short_entry[11] = attributes;
    short_entry[20] = (uint8_t)(file_cluster >> 16);
    short_entry[21] = (uint8_t)(file_cluster >> 24);
    short_entry[26] = (uint8_t)file_cluster;
    short_entry[27] = (uint8_t)(file_cluster >> 8);
    uint8_t sector[FAT32_SECTOR_SIZE];
    uint32_t cluster = directory_cluster;
    while (cluster >= 2 && cluster < 0x0ffffff8)
    {
        for (uint32_t offset = 0; offset < volume.sectors_per_cluster; offset++)
        {
            uint32_t lba = cluster_sector(cluster) + offset;
            enum vfs_status status = volume.read_sector(lba, sector);
            if (status != VFS_OK)
            {
                return status;
            }

            for (unsigned i = 0; i < FAT32_SECTOR_SIZE; i += 32)
            {
                if (sector[i] == 0 || sector[i] == 0xe5)
                {
                    memcpy(sector + i, short_entry, sizeof short_entry);
                    status = volume.write_sector(lba, sector);
                    if (written_sector)
                    {
                        *written_sector = lba;
                    }

                    return status;
                }
            }
        }

        enum vfs_status status;
        cluster = next_cluster(cluster, &status);
        if (status != VFS_OK)
        {
            return status;
        }
    }

    return VFS_IO;
}

enum vfs_status fat32_write_at(const char *path, uint32_t file_offset, const void *data, size_t size)
{
    if (!volume.mounted || !path || !data || !size)
    {
        return VFS_INVALID;
    }

    uint32_t directory_cluster;
    const char *name;
    enum vfs_status status = find_directory(path, &directory_cluster, &name);
    if (status != VFS_OK)
    {
        return status;
    }

    uint8_t entry[32];
    uint32_t entry_sector;
    unsigned entry_offset;
    status = find_directory_entry(directory_cluster, name, entry, &entry_sector, &entry_offset);
    if (status != VFS_OK || entry[11] & 0x10)
    {
        return status == VFS_OK ? VFS_INVALID : status;
    }

    uint32_t existing_size = le32(entry + 28);
    uint32_t cluster = ((uint32_t)le16(entry + 20) << 16) | le16(entry + 26);
    if (cluster < 2)
    {
        status = allocate_cluster(&cluster);
        if (status != VFS_OK)
        {
            return status;
        }
    }

    uint32_t first_cluster = cluster;
    uint32_t remaining_skip = file_offset;
    while (remaining_skip >= volume.cluster_size)
    {
        uint32_t previous = cluster;
        uint32_t next = next_cluster(previous, &status);
        if (status != VFS_OK)
        {
            return status;
        }

        if (next >= 0x0ffffff8)
        {
            status = allocate_cluster(&next);
            if (status != VFS_OK)
            {
                return status;
            }

            status = write_fat_entry(previous, next);
            if (status != VFS_OK)
            {
                return status;
            }
        }

        cluster = next;
        remaining_skip -= volume.cluster_size;
    }

    const uint8_t *source = data;
    size_t remaining = size;
    uint32_t clusters[32];
    size_t cluster_count = 0;
    clusters[cluster_count++] = cluster;
    size_t clusters_needed = (remaining_skip + remaining + volume.cluster_size - 1) / volume.cluster_size;
    while (cluster_count < clusters_needed)
    {
        if (cluster_count >= sizeof clusters / sizeof clusters[0])
        {
            return VFS_IO;
        }

        uint32_t next = next_cluster(clusters[cluster_count - 1], &status);
        if (status != VFS_OK)
        {
            return status;
        }

        if (next >= 0x0ffffff8)
        {
            status = allocate_cluster(&next);
            if (status != VFS_OK)
            {
                return status;
            }

            status = write_fat_entry(clusters[cluster_count - 1], next);
            if (status != VFS_OK)
            {
                return status;
            }
        }

        clusters[cluster_count++] = next;
    }

    for (size_t cluster_index = 0; cluster_index < cluster_count && remaining;)
    {
        cluster = clusters[cluster_index];
        uint32_t run_clusters = 1;
        while (cluster_index + run_clusters < cluster_count &&
               clusters[cluster_index + run_clusters] ==
               clusters[cluster_index + run_clusters - 1] + 1)
        {
            run_clusters++;
        }

        size_t run_bytes = (size_t)run_clusters * volume.cluster_size;
        size_t available = run_bytes - remaining_skip;
        size_t transfer_bytes = remaining < available ? remaining : available;
        if (remaining_skip == 0 && transfer_bytes >= volume.cluster_size &&
            transfer_bytes % volume.cluster_size == 0)
        {
            status = volume.write_sectors(cluster_sector(cluster), source,
                                          (size_t)(transfer_bytes / FAT32_SECTOR_SIZE));
            if (status != VFS_OK)
            {
                return status;
            }

            source += transfer_bytes;
            remaining -= transfer_bytes;
            cluster_index += run_clusters;
            remaining_skip = 0;
            continue;
        }

        uint8_t sector[FAT32_SECTOR_SIZE];
        size_t sector_count = (remaining_skip + transfer_bytes + FAT32_SECTOR_SIZE - 1) /
                              FAT32_SECTOR_SIZE;
        for (size_t sector_index = remaining_skip / FAT32_SECTOR_SIZE;
             sector_index < sector_count && remaining; sector_index++)
        {
            size_t sector_skip = remaining_skip % FAT32_SECTOR_SIZE;
            remaining_skip = 0;
            size_t count = FAT32_SECTOR_SIZE - sector_skip;
            if (count > remaining)
            {
                count = remaining;
            }

            status = volume.read_sector(cluster_sector(cluster) + (uint32_t)sector_index, sector);
            if (status != VFS_OK)
            {
                return status;
            }

            memcpy(sector + sector_skip, source, count);
            status = volume.write_sector(cluster_sector(cluster) + (uint32_t)sector_index, sector);
            if (status != VFS_OK)
            {
                return status;
            }

            source += count;
            remaining -= count;
        }

        cluster_index++;
    }

    uint8_t directory_sector[FAT32_SECTOR_SIZE];
    status = volume.read_sector(entry_sector, directory_sector);
    if (status != VFS_OK)
    {
        return status;
    }

    directory_sector[entry_offset + 20] = (uint8_t)(first_cluster >> 16);
    directory_sector[entry_offset + 21] = (uint8_t)(first_cluster >> 24);
    directory_sector[entry_offset + 26] = (uint8_t)first_cluster;
    directory_sector[entry_offset + 27] = (uint8_t)(first_cluster >> 8);
    uint32_t new_size = file_offset + (uint32_t)size;
    if (new_size < existing_size)
    {
        new_size = existing_size;
    }

    directory_sector[entry_offset + 28] = (uint8_t)new_size;
    directory_sector[entry_offset + 29] = (uint8_t)(new_size >> 8);
    directory_sector[entry_offset + 30] = (uint8_t)(new_size >> 16);
    directory_sector[entry_offset + 31] = (uint8_t)(new_size >> 24);
    return volume.write_sector(entry_sector, directory_sector);
}

enum vfs_status fat32_mkdir(const char *path)
{
    uint32_t directory_cluster;
    const char *name;
    enum vfs_status status = find_directory(path, &directory_cluster, &name);
    if (status != VFS_OK)
    {
        return status;
    }

    uint8_t existing[32];
    uint32_t sector;
    unsigned offset;
    status = find_directory_entry(directory_cluster, name, existing, &sector, &offset);
    if (status == VFS_OK)
    {
        return VFS_OK;
    }

    if (status != VFS_NOT_FOUND && status != VFS_NO_MEDIA)
    {
        return status;
    }

    uint32_t cluster;
    status = allocate_cluster(&cluster);
    if (status != VFS_OK)
    {
        return status;
    }

    uint8_t blank[FAT32_SECTOR_SIZE] = {0};
    for (uint32_t i = 0; i < volume.sectors_per_cluster; i++)
    {
        status = volume.write_sector(cluster_sector(cluster) + i, blank);
        if (status != VFS_OK)
        {
            return status;
        }
    }

    status = write_entry(directory_cluster, name, 0x10, cluster, NULL);
    if (status != VFS_OK)
    {
        return status;
    }

    uint8_t directory_sector[FAT32_SECTOR_SIZE] = {0};
    memset(directory_sector, ' ', 11);
    directory_sector[0] = '.';
    directory_sector[11] = 0x10;
    directory_sector[20] = (uint8_t)(cluster >> 16);
    directory_sector[21] = (uint8_t)(cluster >> 24);
    directory_sector[26] = (uint8_t)cluster;
    directory_sector[27] = (uint8_t)(cluster >> 8);
    memcpy(directory_sector + 32, directory_sector, 32);
    directory_sector[33] = '.';
    directory_sector[43] = 0x10;
    directory_sector[52] = (uint8_t)(directory_cluster >> 16);
    directory_sector[53] = (uint8_t)(directory_cluster >> 24);
    directory_sector[58] = (uint8_t)directory_cluster;
    directory_sector[59] = (uint8_t)(directory_cluster >> 8);
    return volume.write_sector(cluster_sector(cluster), directory_sector);
}

enum vfs_status fat32_remove(const char *path)
{
    uint32_t directory_cluster;
    const char *name;
    enum vfs_status status = find_directory(path, &directory_cluster, &name);
    if (status != VFS_OK)
    {
        return status;
    }

    uint8_t entry[32], sector[FAT32_SECTOR_SIZE];
    uint32_t entry_sector;
    unsigned entry_offset;
    status = find_directory_entry(directory_cluster, name, entry, &entry_sector, &entry_offset);
    if (status != VFS_OK)
    {
        return status;
    }

    if (entry[11] & 0x10)
    {
        uint32_t cluster = ((uint32_t)le16(entry + 20) << 16) | le16(entry + 26);
        for (uint32_t offset = 0; offset < volume.sectors_per_cluster; offset++)
        {
            status = volume.read_sector(cluster_sector(cluster) + offset, sector);
            if (status != VFS_OK)
            {
                return status;
            }

            for (unsigned i = 0; i < FAT32_SECTOR_SIZE; i += 32)
            {
                const uint8_t *child = sector + i;
                if (child[0] == 0)
                {
                    break;
                }

                if (child[0] != 0xe5 && !(child[11] & 0x08) &&
                    memcmp(child, ".          ", 11) != 0 &&
                    memcmp(child, "..         ", 11) != 0)
                {
                    return VFS_BUSY;
                }
            }
        }
    }

    uint32_t file_cluster = ((uint32_t)le16(entry + 20) << 16) | le16(entry + 26);
    status = volume.read_sector(entry_sector, sector);
    if (status != VFS_OK)
    {
        return status;
    }

    sector[entry_offset] = 0xe5;
    status = volume.write_sector(entry_sector, sector);
    if (status != VFS_OK)
    {
        return status;
    }

    uint8_t fat_sector[FAT32_SECTOR_SIZE];
    while (file_cluster >= 2 && file_cluster < 0x0ffffff8)
    {
        uint32_t next = next_cluster(file_cluster, &status);
        if (status != VFS_OK)
        {
            return status;
        }

        uint32_t fat_lba = volume.fat_sector + file_cluster * 4 / volume.bytes_per_sector;
        for (unsigned copy = 0; copy < volume.fats; copy++)
        {
            status = volume.read_sector(fat_lba + copy * volume.sectors_per_fat, fat_sector);
            if (status != VFS_OK)
            {
                return status;
            }

            memset(fat_sector + (file_cluster * 4 % volume.bytes_per_sector), 0, 4);
            status = volume.write_sector(fat_lba + copy * volume.sectors_per_fat, fat_sector);
            if (status != VFS_OK)
            {
                return status;
            }
        }

        file_cluster = next;
    }

    return VFS_OK;
}

void fat32_unmount(void)
{
    memset(&volume, 0, sizeof volume);
}

void fat32_disk_info(struct vfs_disk_info *info)
{
    if (!info)
    {
        return;
    }

    info->partition_present = volume.mounted;
    info->partition_type = volume.partition_type;
    info->disk_signature = volume.disk_signature;
    info->partition_start = volume.partition_start;
    info->partition_sectors = volume.partition_sectors;
}
