a, b = 1, 1
for _ in range(18):
    a, b = b, a + b
print(a)
