import sys, torch
sys.path.insert(0, r"D:\proj\SokuryozuToCSV\proto\hw")
from train_digits import Net
net = Net(); net.load_state_dict(torch.load(sys.argv[1])); net.eval()
torch.onnx.export(net, torch.zeros(1, 1, 28, 28), sys.argv[2], input_names=["x"], output_names=["logits"],
                  dynamic_axes={"x": {0: "n"}, "logits": {0: "n"}}, opset_version=17, dynamo=False)
print("ok")
