CXX ?= g++
CXXFLAGS ?= -O2 -g -Wall -Wextra -Wno-unused-parameter
MIKROPUHE_URL ?= https://luetus.nkl.fi/ladattavat/mikropuhe-linux/mikropuhe.tar.gz
# The Linux build dated 2022-04-27; set MIKROPUHE_SHA256= (empty) to skip the check.
MIKROPUHE_SHA256 ?= 2ceca60c145d77a916594fb037f65edc5c015fd907a9318763c36209318cfb61

mpsay: src/mpsay.cc
	$(CXX) $(CXXFLAGS) -o $@ $< -ldl

# Mikropuhe itself (free for non-commercial use; see README), unpacked into ./mikropuhe
mikropuhe/res:
	curl -fL -o mikropuhe.tar.gz $(MIKROPUHE_URL)
	$(if $(MIKROPUHE_SHA256),echo "$(MIKROPUHE_SHA256)  mikropuhe.tar.gz" | sha256sum -c -)
	mkdir -p mikropuhe
	tar xzf mikropuhe.tar.gz -C mikropuhe
	rm mikropuhe.tar.gz

setup: mpsay mikropuhe/res

demo: setup
	./mpsay -R mikropuhe/res -v mikko -o demo.wav "Hei, olen Mikko. Puhun nyt Linuxilla."
	@echo "wrote demo.wav"

clean:
	rm -f mpsay demo.wav

.PHONY: setup demo clean
