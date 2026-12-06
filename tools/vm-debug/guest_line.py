"""Send one line of text into the focused guest console and press Enter.

Usage: python guest_line.py <file-with-one-line> [wait_seconds]

The text is typed through the vm_input helper, which synthesises Unicode
key events that Hyper-V's console forwards into the guest.
"""
import subprocess
import sys
import time

TOOLS = r'C:\Users\zyh13\Desktop\桌面上的文件夹\编程\2026-12-06-15-47-56\agent7\tools'
PY = sys.executable


def vm(*args):
    subprocess.run([PY, TOOLS + r'\vm_input.py'] + list(args), check=False)


def main():
    path = sys.argv[1]
    wait = float(sys.argv[2]) if len(sys.argv) > 2 else 3.0
    text = open(path, 'r', encoding='utf-8').read().strip()
    vm('type', text)
    time.sleep(0.8)
    vm('key', 'ENTER')
    time.sleep(wait)
    vm('shot', r'C:\Users\zyh13\vm_line.png')
    print('sent:', text)


if __name__ == '__main__':
    main()
