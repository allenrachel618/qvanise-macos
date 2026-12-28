from pathlib import Path

p = Path("/home/rog/projects/macos-qvanise/qvanise-macos/scripts/check_pad_16k.py")
s = p.read_text()
old = '                          for path in patches}, "results": results,'
new = '''                          for path in patches}, "results": results,'''
# replace the dict comprehension key expression
s = s.replace('str(path.relative_to(ROOT)): hashlib.sha256(path.read_bytes()).hexdigest()',
              '(str(path.relative_to(ROOT)) if path.is_relative_to(ROOT) else str(path)): hashlib.sha256(path.read_bytes()).hexdigest()', 1)
p.write_text(s)
print("fixed report path handling")
