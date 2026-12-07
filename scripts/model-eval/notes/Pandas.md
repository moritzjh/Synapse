Pandas builds on NumPy and adds labelled tables (DataFrames) for data analysis in Python.

```python
import pandas as pd
df = pd.read_csv("grades.csv")
df.head(); df.describe()
df[df["score"] > 80].groupby("course")["score"].mean()
```

What is a DataFrame? >> A table with labelled rows and columns, each column a NumPy array
