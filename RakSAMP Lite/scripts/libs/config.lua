function trim(s)
    return s:match("^%s*(.-)%s*$") or s
end

function loadConfig()
    local config = {}
    for line in io.lines("config.txt") do
        local key, value = line:match("([^=]+)=([^=]+)")
        if key and value then
            local trimmedKey = trim(key)
            local trimmedValue = trim(value)
            if trimmedValue == "true" then
                config[trimmedKey] = true
            elseif trimmedValue == "false" then
                config[trimmedKey] = false
            else
                config[trimmedKey] = trimmedValue
            end
        end
    end
    return config
end


local config = loadConfig()