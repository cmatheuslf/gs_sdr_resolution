#!/usr/bin/env bash
set -e

PWD_SOURCE="."

USER_DESTINATION="nascerrgs"
IP_DESTINATION="10.42.1.251"
PWD_DESTINATION="/home/nascerrgs/GS"
DESTINATION="$USER_DESTINATION@$IP_DESTINATION:$PWD_DESTINATION"

scp -r "$PWD_SOURCE"/{Class,satTracker,scripts,tests,gs_executioner.cpp,Makefile,utils} "$DESTINATION"
