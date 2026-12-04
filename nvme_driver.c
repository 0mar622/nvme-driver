
#include <linux/module.h>
#include <linux/pci.h>
#include <linux/init.h>
#include <linux/delay.h>
#include <linux/dma-mapping.h>
#include <linux/slab.h>

#define ADMIN_QUEUE_DEPTH 64

// Called when Linux finds a matching PCI device
static int my_nvme_probe(struct pci_dev *pdev,
                         const struct pci_device_id *id)
{
    // Enable the PCIe device to respond to MMIO transactions
    int ret;
    ret = pci_enable_device(pdev);
    if(ret) {
        pr_err("Failed to enable NVMe device\n");
        return ret;
    }

    // Request ownership of the BAR0 MMIO region
    ret = pci_request_region(pdev, 0, "my_nvme");
    if (ret) {
    	pr_err("Failed to claim BAR0\n");
    	pci_disable_device(pdev);
        return ret;
    }

    // Map BAR0's physical MMIO region into kernel virtual memory
    void __iomem *regs = pci_iomap(pdev, 0, 0);

    if (!regs) {
    	pr_err("Failed to map BAR0\n");
    	pci_release_region(pdev, 0);
    	pci_disable_device(pdev);
    	return -ENOMEM;
    }

    // Save regs for remove()
    pci_set_drvdata(pdev, regs);

    // Read a 32-bit NVMe hardware CAP register via MMIO
    u32 value = readl(regs);
    pr_info("NVMe CAP register (lower 32 bits): 0x%08x\n", value);

    // Read 32-bit CC and CSTS registers
    u32 cc = readl(regs + 0x14);
    u32 csts = readl(regs + 0x1C);

    pr_info("NVMe CC: 0x%08x\n", cc);
    pr_info("NVMe CSTS: 0x%08x\n", csts);

    // Clear CC.EN (set that bit to 0)
    cc &= ~0x1;

    // Write updated CC register
    writel(cc, regs + 0x14);
    int timeout = 5000;

    // Keep checking whether controller got disabled within the time frame
    while(timeout > 0) {
        csts = readl(regs + 0x1C);
        if(!(csts & 0x1))
            break;	// RDY = 0, controller disabled
        msleep(1);
        timeout--;
    }


    if (timeout == 0) {
    	pr_err("NVMe controller disable timed out\n");

    	pci_iounmap(pdev, regs);
    	pci_release_region(pdev, 0);
    	pci_disable_device(pdev);

    	return -ETIMEDOUT;
    }

    pr_info("NVMe controller successfully disabled\n");
    pr_info("NVMe CSTS after disable: 0x%08x\n", csts);
    pr_info("RDY bit: %u\n", csts & 0x1);


    ret = dma_set_mask_and_coherent(&pdev->dev, DMA_BIT_MASK(64));

    if (ret) {
    	pci_iounmap(pdev, regs);
    	pci_release_region(pdev, 0);
    	pci_disable_device(pdev);
    	return ret;
    }

    pci_set_master(pdev);

    dma_addr_t asq_dma;
    dma_addr_t acq_dma;

    void *asq = dma_alloc_coherent(
    	&pdev->dev,
    	ADMIN_QUEUE_DEPTH * 64,
    	&asq_dma,
    	GFP_KERNEL
    );

    if (!asq) {
    	ret = -ENOMEM;
    	goto err_dma;
    }

    void *acq = dma_alloc_coherent(
    	&pdev->dev,
    	ADMIN_QUEUE_DEPTH * 16,
    	&acq_dma,
    	GFP_KERNEL
    );

    if (!acq) {
    	ret = -ENOMEM;
    	goto err_asq;
    }

    u32 aqa = ((ADMIN_QUEUE_DEPTH - 1) << 16) |
           (ADMIN_QUEUE_DEPTH - 1);

    writel(aqa, regs + 0x24);

    writeq(asq_dma, regs + 0x28);
    writeq(acq_dma, regs + 0x30);

    return 0;

    err_asq:
    	dma_free_coherent(&pdev->dev,
                      ADMIN_QUEUE_DEPTH * 64,
                      asq, asq_dma);

    err_dma:
    	pci_clear_master(pdev);
    	pci_iounmap(pdev, regs);
    	pci_release_region(pdev, 0);
    	pci_disable_device(pdev);
    	return ret;
}

// Called when the driver is detached
static void my_nvme_remove(struct pci_dev *pdev)
{
    void __iomem *regs = pci_get_drvdata(pdev);

    pci_iounmap(pdev, regs);
    pci_release_region(pdev, 0);
    pci_disable_device(pdev);

    pr_info("NVMe driver removed\n");
}

// IDs of devices our driver supports
static const struct pci_device_id my_nvme_ids[] = {
    { PCI_DEVICE(0x1b36, 0x0010) },
    { 0 }
};

MODULE_DEVICE_TABLE(pci, my_nvme_ids);

// Define our PCI driver
static struct pci_driver my_nvme_driver = {
    .name = "my_nvme",
    .id_table = my_nvme_ids,
    .probe = my_nvme_probe,
    .remove = my_nvme_remove,
};

// Register/unregister driver with PCI subsystem
module_pci_driver(my_nvme_driver);

MODULE_LICENSE("GPL");
MODULE_DESCRIPTION("Simple experimental NVMe PCIe driver");
