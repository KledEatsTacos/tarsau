#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/stat.h>
#include <sys/types.h>
#include <unistd.h>
#include <errno.h>

#define MAX_FILES 32
#define MAX_TOTAL_SIZE (200L * 1024 * 1024)  // 200 MB sınırı
#define HEADER_SIZE_FIELD 10

// Dosya izinlerini stringe çeviriyor (rwxrwxrwx formatı için)
void mode_to_str(mode_t mode, char *str) {
    str[0] = (mode & S_IRUSR) ? 'r' : '-';
    str[1] = (mode & S_IWUSR) ? 'w' : '-';
    str[2] = (mode & S_IXUSR) ? 'x' : '-';
    str[3] = (mode & S_IRGRP) ? 'r' : '-';
    str[4] = (mode & S_IWGRP) ? 'w' : '-';
    str[5] = (mode & S_IXGRP) ? 'x' : '-';
    str[6] = (mode & S_IROTH) ? 'r' : '-';
    str[7] = (mode & S_IWOTH) ? 'w' : '-';
    str[8] = (mode & S_IXOTH) ? 'x' : '-';
    str[9] = '\0';
}

// rwxrwxrwx stringini geri mode_t yapısına çevirir (dosyaları çıkarırken lazım)
mode_t str_to_mode(const char *str) {
    mode_t mode = 0;
    if (str[0] == 'r') mode |= S_IRUSR;
    if (str[1] == 'w') mode |= S_IWUSR;
    if (str[2] == 'x') mode |= S_IXUSR;
    if (str[3] == 'r') mode |= S_IRGRP;
    if (str[4] == 'w') mode |= S_IWGRP;
    if (str[5] == 'x') mode |= S_IXGRP;
    if (str[6] == 'r') mode |= S_IROTH;
    if (str[7] == 'w') mode |= S_IWOTH;
    if (str[8] == 'x') mode |= S_IXOTH;
    return mode;
}

// Sadece ASCII karakterler mi var diye kontrol eden fonksiyon
int is_text_file(const char *path) {
    FILE *fp = fopen(path, "rb");
    if (!fp) return 0;

    int ch;
    while ((ch = fgetc(fp)) != EOF) {
        // 127'den büyükse standart ASCII değildir
        if ((unsigned char)ch > 127) {
            fclose(fp);
            return 0;
        }
    }
    fclose(fp);
    return 1;
}

// -b ile arşiv oluşturma kısmı
int bundle_files(int file_count, char *files[], const char *output) {

    // max dosya sınırı kontrolü
    if (file_count > MAX_FILES) {
        fprintf(stderr, "Hata: Giris dosyasi sayisi en fazla %d olabilir.\n", MAX_FILES);
        return 1;
    }

    struct stat file_stats[MAX_FILES];
    long total_size = 0;

    // dosyaları tek tek kontrol et (var mı, text mi)
    for (int i = 0; i < file_count; i++) {
        if (stat(files[i], &file_stats[i]) != 0) {
            fprintf(stderr, "%s giris dosyasi bulunamadi!\n", files[i]);
            return 1;
        }
        // normal dosya mı diye bak
        if (!S_ISREG(file_stats[i].st_mode)) {
            fprintf(stderr, "%s giris dosyasinin formati uyumsuzdur!\n", files[i]);
            return 1;
        }
        // ASCII kontrolü
        if (!is_text_file(files[i])) {
            fprintf(stderr, "%s giris dosyasinin formati uyumsuzdur!\n", files[i]);
            return 1;
        }
        total_size += file_stats[i].st_size;
    }

    // 200MB sınırını aştı mı?
    if (total_size > MAX_TOTAL_SIZE) {
        fprintf(stderr, "Hata: Toplam dosya boyutu 200 MB'i gecemez.\n");
        return 1;
    }

    // başlık kısmını oluşturuyoruz: |isim,izin,boyut|isim2,izin2,boyut2|
    char *header_records = (char *)malloc(MAX_FILES * 300);
    if (!header_records) {
        fprintf(stderr, "Bellek tahsisi basarisiz!\n");
        return 1;
    }
    header_records[0] = '\0';

    for (int i = 0; i < file_count; i++) {
        char perm_str[10];
        mode_to_str(file_stats[i].st_mode, perm_str);

        char record[512];
        snprintf(record, sizeof(record), "|%s,%s,%ld", files[i], perm_str, (long)file_stats[i].st_size);
        strcat(header_records, record);
    }
    strcat(header_records, "|"); // en sona da pipe ekle

    // başlığın toplam boyutu (ilk 10 byte + kayıtlar)
    long header_size = HEADER_SIZE_FIELD + (long)strlen(header_records);

    FILE *out = fopen(output, "w");
    if (!out) {
        fprintf(stderr, "Hata: Cikti dosyasi olusturulamadi: %s\n", output);
        free(header_records);
        return 1;
    }

    // ilk 10 byte'a başlık boyutunu yaz (0000000099 gibi)
    fprintf(out, "%010ld", header_size);

    // kayıtları yaz
    fprintf(out, "%s", header_records);
    free(header_records);

    // dosyaların içeriklerini birleştirip yaz
    for (int i = 0; i < file_count; i++) {
        FILE *in = fopen(files[i], "r");
        if (!in) {
            fprintf(stderr, "Hata: Dosya okunamadi: %s\n", files[i]);
            fclose(out);
            return 1;
        }
        int ch;
        while ((ch = fgetc(in)) != EOF) {
            fputc(ch, out);
        }
        fclose(in);
    }

    fclose(out);
    printf("Dosyalar birlestirildi.\n");
    return 0;
}

// -a ile arşivi çıkarma kısmı
int extract_archive(const char *archive, const char *dir) {

    // uzantı kontrolü
    const char *ext = strrchr(archive, '.');
    if (!ext || strcmp(ext, ".sau") != 0) {
        fprintf(stderr, "Arsiv dosyasi uygunsuz veya bozuk!\n");
        return 1;
    }

    FILE *fp = fopen(archive, "r");
    if (!fp) {
        fprintf(stderr, "Arsiv dosyasi uygunsuz veya bozuk!\n");
        return 1;
    }

    // ilk 10 byte'ı okuyup başlık boyutunu öğreniyoruz
    char size_str[HEADER_SIZE_FIELD + 1];
    if (fread(size_str, 1, HEADER_SIZE_FIELD, fp) != HEADER_SIZE_FIELD) {
        fprintf(stderr, "Arsiv dosyasi uygunsuz veya bozuk!\n");
        fclose(fp);
        return 1;
    }
    size_str[HEADER_SIZE_FIELD] = '\0';

    long header_size = atol(size_str);
    if (header_size <= HEADER_SIZE_FIELD) {
        fprintf(stderr, "Arsiv dosyasi uygunsuz veya bozuk!\n");
        fclose(fp);
        return 1;
    }

    // başlığın geri kalanını oku
    long records_len = header_size - HEADER_SIZE_FIELD;
    char *header = (char *)malloc(records_len + 1);
    if (!header) {
        fprintf(stderr, "Bellek tahsisi basarisiz!\n");
        fclose(fp);
        return 1;
    }

    if ((long)fread(header, 1, records_len, fp) != records_len) {
        fprintf(stderr, "Arsiv dosyasi uygunsuz veya bozuk!\n");
        free(header);
        fclose(fp);
        return 1;
    }
    header[records_len] = '\0';

    // hedef dizin verilmişse oluştur
    if (dir) {
        struct stat st;
        if (stat(dir, &st) != 0) {
            if (mkdir(dir, 0755) != 0 && errno != EEXIST) {
                fprintf(stderr, "Dizin olusturulamadi: %s\n", dir);
                free(header);
                fclose(fp);
                return 1;
            }
        }
    }

    // ayrıştırılacak dosya bilgileri için struct
    typedef struct {
        char name[256];
        char perm[10];
        long size;
    } FileEntry;

    FileEntry entries[MAX_FILES];
    int entry_count = 0;

    // header'ı parçala
    char *ptr = header;
    while (*ptr && entry_count < MAX_FILES) {
        if (*ptr == '|') ptr++; // baştaki pipe'ı atla
        if (*ptr == '\0') break;

        char *end = strchr(ptr, '|');
        if (!end) break;

        *end = '\0'; // geçici olarak stringi sonlandır

        char name[256], perm[10];
        long size;
        if (sscanf(ptr, "%[^,],%[^,],%ld", name, perm, &size) == 3) {
            strncpy(entries[entry_count].name, name, 255);
            entries[entry_count].name[255] = '\0';
            strncpy(entries[entry_count].perm, perm, 9);
            entries[entry_count].perm[9] = '\0';
            entries[entry_count].size = size;
            entry_count++;
        }

        ptr = end + 1;
    }

    if (entry_count == 0) {
        fprintf(stderr, "Arsiv dosyasi uygunsuz veya bozuk!\n");
        free(header);
        fclose(fp);
        return 1;
    }

    // dosyaları tek tek çıkar
    for (int i = 0; i < entry_count; i++) {
        char filepath[512];
        if (dir) {
            snprintf(filepath, sizeof(filepath), "%s/%s", dir, entries[i].name);
        } else {
            snprintf(filepath, sizeof(filepath), "%s", entries[i].name);
        }

        FILE *out = fopen(filepath, "w");
        if (!out) {
            fprintf(stderr, "Dosya olusturulamadi: %s\n", filepath);
            free(header);
            fclose(fp);
            return 1;
        }

        // boyutu kadar byte oku ve yaz
        for (long j = 0; j < entries[i].size; j++) {
            int ch = fgetc(fp);
            if (ch == EOF) {
                fprintf(stderr, "Arsiv dosyasi uygunsuz veya bozuk!\n");
                fclose(out);
                free(header);
                fclose(fp);
                return 1;
            }
            fputc(ch, out);
        }

        fclose(out);

        // izinleri geri yükle
        mode_t mode = str_to_mode(entries[i].perm);
        chmod(filepath, mode);
    }

    // başarı mesajını yazdır
    if (dir) {
        printf("%s dizininde ", dir);
    }
    for (int i = 0; i < entry_count; i++) {
        if (i == entry_count - 1 && entry_count > 1) {
            printf(" ve %s", entries[i].name);
        } else if (i > 0) {
            printf(", %s", entries[i].name);
        } else {
            printf("%s", entries[i].name);
        }
    }
    printf(" dosyalari acildi.\n");

    free(header);
    fclose(fp);
    return 0;
}

int main(int argc, char *argv[]) {

    if (argc < 3) {
        fprintf(stderr, "Kullanim:\n");
        fprintf(stderr, "  tarsau -b dosya1 dosya2 ... [-o arsiv.sau]\n");
        fprintf(stderr, "  tarsau -a arsiv.sau [dizin]\n");
        return 1;
    }

    // arşivleme modu
    if (strcmp(argv[1], "-b") == 0) {
        char *files[MAX_FILES];
        int file_count = 0;
        const char *output = "a.sau"; // default isim

        for (int i = 2; i < argc; i++) {
            if (strcmp(argv[i], "-o") == 0) {
                if (i + 1 < argc) {
                    output = argv[i + 1];
                    i++; 
                } else {
                    fprintf(stderr, "Hata: -o parametresinden sonra dosya adi belirtilmelidir.\n");
                    return 1;
                }
            } else {
                if (file_count >= MAX_FILES) {
                    fprintf(stderr, "Hata: Giris dosyasi sayisi en fazla %d olabilir.\n", MAX_FILES);
                    return 1;
                }
                files[file_count++] = argv[i];
            }
        }

        if (file_count == 0) {
            fprintf(stderr, "Hata: En az bir giris dosyasi belirtilmelidir.\n");
            return 1;
        }

        return bundle_files(file_count, files, output);
    }

    // çıkarma modu
    if (strcmp(argv[1], "-a") == 0) {
        if (argc < 3 || argc > 4) {
            fprintf(stderr, "Kullanim: tarsau -a arsiv.sau [dizin]\n");
            return 1;
        }

        const char *archive = argv[2];
        const char *dir = (argc == 4) ? argv[3] : NULL;

        return extract_archive(archive, dir);
    }

    fprintf(stderr, "Hata: Gecersiz parametre. -b veya -a kullaniniz.\n");
    return 1;
}
