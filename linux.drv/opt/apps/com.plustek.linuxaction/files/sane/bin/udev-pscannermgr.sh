#!/bin/sh

MODE=$1
VID=$2
PID=$3

ResetFile='/tmp/pscanner-reset_'$2'_'$3
ScannerList='/tmp/pscanner-list'
touch $ScannerList

if [ "${MODE}" = "add" ]
then
	echo "udev $1. Reset type 1. Update $ResetFile";
	sed -i '/'$2'_'$3'/d' $ScannerList
	`echo 1 > $ResetFile`
	`echo $2_$3,1 >> $ScannerList`
	chmod 766 $ResetFile
fi

if [ "${MODE}" = "remove" ]
then
	echo "udev $1. Reset type 2. Update $ResetFile";
	sed -i '/'$2'_'$3'/d' $ScannerList
	`echo 2 > $ResetFile`
	`echo $2_$3,0 >> $ScannerList`
	chmod 766 $ResetFile
fi
