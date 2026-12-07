## Arrays

```python
import numpy as np
a = np.array([1, 2, 3])          # one-dimensional array, shape (3,)
b = np.array([[1, 2], [3, 4]])  # two-dimensional array
a.ndim, a.shape, a.dtype         # dimensions, shape, type
```

## Indexing and slicing

```python
m = np.arange(12).reshape(3, 4)
m[1, 2]       # element in row 1, column 2
m[:, 0]       # first column
m[0, ::2]     # every second element of the first row
```

## Math and statistics

```python
np.zeros((2, 3)); np.ones(4); np.random.rand(3)
a * 2 + 1; np.sin(a); a @ a
np.mean(m, axis=0); np.std(m); np.max(m)
```
