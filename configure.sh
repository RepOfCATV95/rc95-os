#!/bin/sh

if [ "x$ROS_ARCH" = "x" ]; then
	echo "Could not detect RC95-OS build environment."
	exit 1
fi

BUILD_ENVIRONMENT=MinGW
ARCH=$ROS_ARCH
REPCATV_SOURCE_DIR=$(cd `dirname $0` && pwd)
REPCATV_OUTPUT_PATH=output-$BUILD_ENVIRONMENT-$ARCH

usage() {
	echo "Invalid parameter given."
	exit 1
}

CMAKE_GENERATOR="Ninja"
while [ $# -gt 0 ]; do
	case $1 in
		-D)
			shift
			if echo "x$1" | grep 'x?*=*' > /dev/null; then
				ROS_CMAKEOPTS=$ROS_CMAKEOPTS" -D $1"
			else
				usage
			fi
		;;

		-D?*=*|-D?*)
			ROS_CMAKEOPTS=$ROS_CMAKEOPTS" $1"
		;;
		makefiles|Makefiles)
			CMAKE_GENERATOR="Unix Makefiles"
		;;
		*)
			usage
	esac

	shift
done

echo "Configuring a new RC95-OS build on:"
echo $(uname -srvpio); echo

if [ "$REPCATV_SOURCE_DIR" = "$PWD" ]; then
	echo "Creating directories in $REPCATV_OUTPUT_PATH"
	mkdir -p "$REPCATV_OUTPUT_PATH"
	cd "$REPCATV_OUTPUT_PATH"
fi

rm -f CMakeCache.txt host-tools/CMakeCache.txt

cmake -G "$CMAKE_GENERATOR" -DENABLE_CCACHE:BOOL=0 -DCMAKE_TOOLCHAIN_FILE:FILEPATH=toolchain-gcc.cmake -DARCH:STRING=$ARCH $EXTRA_ARGS $ROS_CMAKEOPTS "$REPCATV_SOURCE_DIR"
if [ $? -ne 0 ]; then
    echo "An error occurred while configuring RC95-OS"
    exit 1
fi

echo "Configure script complete! Execute appropriate build commands (e.g. ninja, make, makex, etc.) from $REPCATV_OUTPUT_PATH"
