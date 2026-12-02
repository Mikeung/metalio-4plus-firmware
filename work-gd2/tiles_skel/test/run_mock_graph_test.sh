#!/bin/sh
# Mock test hop dong Microsoft Graph cho GĐ5-E: server Graph gia +
# device gia Python bam dung giao thuc HTTP cua onedrive.c.
set -e
cd "$(dirname "$0")"
exec python3 mock_graph_test.py
