"""Type a command into the Win7 guest's Run dialog and press Enter.

The command string is passed through a file so that no shell quoting is
involved on the host side.
"""
import subprocess
import sys
import time

TOOLS = r'C:\Users\zyh13\Desktop\桌面上的文件夹\编程\2026-12-06-15-47-56\agent7\tools'
PY = sys.executable


def run(args):
    subprocess.run([PY, TOOLS + r'\vm_input.py'] + args, check=False)


def main():
    cmdfile = sys.argv[1]
    text = open(cmdfile, 'r', encoding='utf-8').read().strip()
    wait = float(sys.argv[2]) if len(sys.argv) > 2 else 4.0
    run(['hotkey', 'CTRL', 'A'])
    time.sleep(0.5)
    run(['type', text])
    time.sleep(0.8)
    run(['key', 'ENTER'])
    time.sleep(wait)
    run(['shot', r'C:\Users\zyh13\vm_cmd.png'])
    print('sent:', text)


if __name__ == '__main__':
    main()
