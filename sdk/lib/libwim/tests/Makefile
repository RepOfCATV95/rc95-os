# Standalone host build of the libwim unit tests (not part of the ReactOS build).
# Library sources are built with strict C99; test drivers use gnu99 so that
# wimlib.h (used only as an interop oracle) sees POSIX types.
INC = -I../../../include/reactos/libs -I..
WARN = -Wall -Wextra -O2 -g
LIBSRC = ../xpress_huff.c

xh_interop: xh_interop.c $(LIBSRC)
	$(CC) -std=gnu99 $(WARN) $(INC) -o $@ xh_interop.c $(LIBSRC) -lwim

# Every library source except the capture/CLI layers; enough for reader/writer.
ALLSRC = $(addprefix ../,wim_codec.c wim_io.c wim_write.c sha1.c wim_read.c wim_image.c \
  wim_xpress.c wim_xpress_huffman.c xpress_huff.c wim_lzx.c wim_lzms.c lzms_bitstream.c \
  lzms_range.c lzms_dictionary.c lzms_token.c lzms_probability.c lzms_huffman.c \
  lzms_range16.c lzms_context.c lzms_slots.c lzms_block.c)

identity_verify_test: identity_verify_test.c $(ALLSRC)
	$(CC) -std=gnu99 -O2 -g -Wall -Wextra -Wno-unused-parameter $(INC) -o $@ identity_verify_test.c $(ALLSRC)

rewrite_test: rewrite_test.c $(ALLSRC)
	$(CC) -std=gnu99 -O2 -g -w $(INC) -o $@ rewrite_test.c $(ALLSRC)

CORESRC = $(ALLSRC) ../wimcore.c ../wimboot.c
core_boot_test: core_boot_test.c $(CORESRC)
	$(CC) -std=gnu99 -O2 -g -Wall -Wextra -Wno-unused-parameter $(INC) -o $@ core_boot_test.c $(CORESRC)

fuzz_test: fuzz_test.c $(CORESRC)
	$(CC) -std=gnu99 -O1 -g -fsanitize=address,undefined -fno-sanitize-recover=undefined -w $(INC) -o $@ fuzz_test.c $(CORESRC)

asan_core_boot_test: core_boot_test.c $(CORESRC)
	$(CC) -std=gnu99 -O1 -g -fsanitize=address,undefined -fno-sanitize-recover=undefined -w $(INC) -o $@ core_boot_test.c $(CORESRC)

asan_xh_interop: xh_interop.c ../xpress_huff.c
	$(CC) -std=gnu99 -O1 -g -fsanitize=address,undefined -fno-sanitize-recover=undefined -w $(INC) -o $@ xh_interop.c ../xpress_huff.c -lwim

# `make check` needs wimlib-imagex + libwim-dev (the oracle) and a scratch dir.
check: xh_interop core_boot_test rewrite_test fuzz_test identity_verify_test
	./identity_verify_test
	./xh_interop
	sh ./make_fixtures.sh /tmp/libwim-fixtures
	./core_boot_test /tmp/libwim-fixtures/wimboot.wim /tmp/libwim-fixtures/xpress32k.wim \
	    /tmp/libwim-fixtures/none.wim /tmp/libwim-fixtures/lzx.wim
	./fuzz_test /tmp/libwim-fixtures/wimboot.wim
	./rewrite_test /tmp/libwim-fixtures/xpress32k.wim /tmp/libwim-fixtures/rewritten.wim 4096
	wimlib-imagex verify /tmp/libwim-fixtures/rewritten.wim

clean:
	rm -f xh_interop core_boot_test rewrite_test fuzz_test asan_core_boot_test asan_xh_interop identity_verify_test
