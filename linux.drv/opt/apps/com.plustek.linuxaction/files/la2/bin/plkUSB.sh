#!/bin/bash

MODE=$1
ppid=`cat /tmp/ppid_LAII.txt`

if [ "${MODE}" == "remove" ]; then
	kill -SIGRTMIN+2 ${ppid}
fi

if [ "${MODE}" == "add" ]; then
	kill -SIGRTMIN+3 ${ppid}	
fi



