import os
import subprocess
import sys
from collections import defaultdict
from multiprocessing import Pool, cpu_count # <-- CRITICAL IMPORT

# --- Configuration ---
COMPILER = "x86_64-elf-gcc" 
SOURCE_EXTENSIONS = ('.c', '.h', '.cpp')
OUTPUT_EXT = '.o'

# --- 1. Worker Function ---
def compile_file(file_path: str) -> tuple[bool, str]:
    """
    Attempts to compile a single file and returns whether it succeeded 
    and the compiler's output/error message.
    """
    command = [
        COMPILER, 
        "-c", 
        file_path, 
        "-o", 
        file_path.replace(os.path.splitext(file_path)[1], OUTPUT_EXT)
    ]
    
    try:
        result = subprocess.run(
            command, 
            capture_output=True, 
            text=True, 
            check=False, 
            encoding='utf-8'
        )
        
        if result.returncode == 0:
            return (True, "SUCCESS")
        else:
            error_output = f"--- Compilation Failed (Exit Code {result.returncode}) ---\n"
            error_output += f"Command: {' '.join(command)}\n"
            error_output += f"--- STDOUT ---\n{result.stdout}\n"
            error_output += f"--- STDERR ---\n{result.stderr}"
            return (False, error_output)

    except FileNotFoundError:
        return (False, f"FATAL ERROR: Compiler '{COMPILER}' not found. Is it in your PATH?")
    except Exception as e:
        return (False, f"UNEXPECTED ERROR during compilation: {e}")


# --- 2. Main Scanner Function ---
def scan_repository_parallel(root_dir: str):
    """
    Walks through the directory structure and compiles files using a process pool.
    """
    print(f"🚀 Starting PARALLEL CodeOS Bug Scan in: {root_dir}")
    print(f"Utilizing {cpu_count()} CPU cores for maximum speed...")
    print("--------------------------------------------------")
    
    # 1. Find all files first
    all_files_to_scan = []
    for root, _, files in os.walk(root_dir):
        for file_name in files:
            if file_name.endswith(SOURCE_EXTENSIONS):
                file_path = os.path.join(root, file_name)
                # Skip the script itself
                if file_name == 'bug_scanner.py':
                    continue
                all_files_to_scan.append(file_path)

    print(f"Found {len(all_files_to_scan)} files to check. Starting compilation...")

    # 2. Use the Process Pool to compile them all at once
    results = []
    # Use the context manager 'with' for automatic cleanup
    with Pool(processes=cpu_count()) as pool:
        results = pool.map(compile_file, all_files_to_scan)

    # 3. Process the results
    bugged_files = defaultdict(list)
    total_files_scanned = len(all_files_to_scan)
    
    for file_path, (success, output) in zip(all_files_to_scan, results):
        if not success:
            bugged_files[file_path].append(output)

    # --- Reporting ---
    print("\n===================================================")
    print(f"✅ SCAN COMPLETE! Scanned {total_files_scanned} source files.")
    
    if not bugged_files:
        print("\n✨✨✨ NO COMPILATION ERRORS FOUND! ✨✨✨")
        print("Your code is clean! Time to build the ISO!")
        return

    print(f"\n❌❌❌ {len(bugged_files)} FILE(S) FOUND WITH COMPILATION ERRORS! ❌❌❌")
    
    # Print detailed report
    for file_path, errors in bugged_files.items():
        print(f"\n===================================================")
        print(f"🚨 FILE: {file_path}")
        
        for i, error in enumerate(errors):
            print(f"--- ERROR #{i+1} ---")
            print(error)
            
    print("\n===================================================")
    print("Scan finished. Review the files above to fix the bugs!")


# --- 3. Execution Block (The Call) ---
if __name__ == "__main__":
    # Get the directory where this script is saved
    ROOT_DIRECTORY = os.path.dirname(os.path.abspath(__file__))
    
    # Execute the main function
    scan_repository_parallel(ROOT_DIRECTORY)
