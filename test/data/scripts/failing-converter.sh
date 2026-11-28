#!/bin/sh
# Stand-in converter that writes to both streams and fails.
echo "normal output"
echo "something went wrong" >&2
exit 3
