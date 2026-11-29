# Lets the server tests import the "server" package when pytest is run from the repository root:
#   pytest -q server/tests
import os
import sys

ROOT = os.path.dirname(os.path.dirname(os.path.dirname(os.path.abspath(__file__))))
if ROOT not in sys.path:
    sys.path.insert(0, ROOT)
os.environ.setdefault("SHERIFF_KEY", "test-key")
