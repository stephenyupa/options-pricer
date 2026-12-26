/ dealer.q - replay one simulated client flow against the 2023 quotes
rfq:loadrfq `:data/rfq.csv
pol0:run[0f;0f]                                    / hedge every deal
pol1:run[0f;20f]                                   / hold up to 20m, no shading
pol2:run[0.2;2f]                                   / shade, hedge past 2m
