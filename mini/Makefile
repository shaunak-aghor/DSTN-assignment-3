all:
	mkdir -p build
	gcc -Wall -O2 -D_FILE_OFFSET_BITS=64 -Iinclude -I/usr/include/fuse3 -o build/ext4fuse src/main.c src/ops.c src/dir.c src/journal.c src/disk.c -lfuse3
	gcc -Wall -O2 -Iinclude -o build/ext4backup src/ext4backup.c src/journal.c src/disk.c

image:
	bash ../scripts/mkimg.sh test.img 128M 8192

clean:
	rm -rf build test.img
