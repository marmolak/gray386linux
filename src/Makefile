.PHONY: all
all:
	./graybuild.sh

# Image with the tests from test/ in /test (results/bzImage-test).
.PHONY: testbuild
testbuild:
	./graybuild.sh --test

.PHONY: clean
clean:
	rm -rf ./gray386/lib/
	rm -rf ./gray386/_install
	rm -rf ./gray386/_test
	rm -rf ./gray386/include
	rm -rf ./gray386/bin/*
	./grayclean.sh
