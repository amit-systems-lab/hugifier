#!/bin/bash
# Generate library paths header file from system configuration

OUTPUT_FILE="${1:-src/libpaths.h}"

# Create header guard
cat > "$OUTPUT_FILE" << 'EOF'
#ifndef LIBPATHS_H
#define LIBPATHS_H

/* Auto-generated library search paths */
static const char *search_paths[] = {
EOF

# Function to add unique paths
declare -A seen_paths

add_path() {
    local path="$1"
    # Ensure path ends with /
    [[ "$path" != */ ]] && path="$path/"
    
    # Skip if already seen
    if [[ -z "${seen_paths[$path]}" ]] && [[ -d "$path" ]]; then
        seen_paths[$path]=1
        echo "    \"$path\"," >> "$OUTPUT_FILE"
    fi
}

# Method 1: Parse ldconfig output
if command -v ldconfig >/dev/null 2>&1; then
    # Get library paths from ldconfig
    ldconfig -v 2>/dev/null | grep -E '^/' | sed 's/:$//' | while read -r path; do
        add_path "$path"
    done
fi

# Method 2: Parse /etc/ld.so.conf and included files
if [[ -f /etc/ld.so.conf ]]; then
    # Function to process ld.so.conf files recursively
    process_ld_conf() {
        local conf_file="$1"
        while IFS= read -r line; do
            # Skip comments and empty lines
            [[ "$line" =~ ^[[:space:]]*# ]] && continue
            [[ -z "$line" ]] && continue
            
            # Handle include directives
            if [[ "$line" =~ ^include[[:space:]]+(.*) ]]; then
                local pattern="${BASH_REMATCH[1]}"
                # Expand glob pattern
                for included in $pattern; do
                    if [[ -f "$included" ]]; then
                        process_ld_conf "$included"
                    fi
                done
            else
                # It's a path
                add_path "$line"
            fi
        done < "$conf_file"
    }
    
    process_ld_conf "/etc/ld.so.conf"
fi

# Method 3: Add architecture-specific multiarch paths
case "$(uname -m)" in
    x86_64)
        add_path "/lib/x86_64-linux-gnu"
        add_path "/usr/lib/x86_64-linux-gnu"
        ;;
    aarch64)
        add_path "/lib/aarch64-linux-gnu"
        add_path "/usr/lib/aarch64-linux-gnu"
        ;;
    i?86)
        add_path "/lib/i386-linux-gnu"
        add_path "/usr/lib/i386-linux-gnu"
        ;;
    armv7*)
        add_path "/lib/arm-linux-gnueabihf"
        add_path "/usr/lib/arm-linux-gnueabihf"
        ;;
esac

# Method 4: Add standard paths as fallback
for path in /lib64 /usr/lib64 /lib /usr/lib /usr/local/lib /usr/local/lib64; do
    add_path "$path"
done

# Close the array
cat >> "$OUTPUT_FILE" << 'EOF'
    NULL
};

#endif /* LIBPATHS_H */
EOF

echo "Generated $OUTPUT_FILE with $(grep -c '^ *"/' "$OUTPUT_FILE") library paths"